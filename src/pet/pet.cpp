#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "card.hpp"
#include "include/anime.hpp"
#include "include/chat.hpp"
#include "include/dialog.hpp"
#include "include/graphic.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <random>
#include <string>
#include <thread>

namespace
{
    const std::chrono::milliseconds DRAG_HOLD{20}; // 按住这么久才算拖动, 单击不闪 drag 姿势

    // 无人操作时自己溜达: 待机几秒 -> 缓动走向随机目标 -> 再待机
    struct Wander
    {
        std::mt19937 rng{std::random_device{}()};
        bool walking = false;
        bool faceLeft = false; // walk 贴图朝右, 向左走时镜像
        double startX = 0, startY = 0, targetX = 0, targetY = 0;
        std::chrono::steady_clock::time_point walkStart, walkEnd, nextMoveAt;

        double uniform(double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng); }

        void rest(std::chrono::steady_clock::time_point now)
        {
            walking = false;
            nextMoveAt = now + std::chrono::milliseconds(std::uniform_int_distribution<int>(4000, 12000)(rng));
        }

        void pick(GLFWwindow *window, int side)
        {
            GLFWmonitor *monitor = glfwGetPrimaryMonitor();
            int areaX = 0, areaY = 0, areaW = 0, areaH = 0;
            if (monitor == nullptr) return;
            glfwGetMonitorWorkarea(monitor, &areaX, &areaY, &areaW, &areaH);
            if (areaW <= 0 || areaH <= 0) return;
            const int maxX = std::max(areaX, std::max(areaX, areaX + areaW - side)), maxY = std::max(areaY, std::max(areaY, areaY + areaH - side));
            int winX = 0, winY = 0;
            glfwGetWindowPos(window, &winX, &winY);
            const int curX = std::clamp(winX, areaX, maxX), curY = std::clamp(winY, areaY, maxY);
            if (curX != winX || curY != winY)
                glfwSetWindowPos(window, curX, curY); // 显示器配置变过, 先拉回可见区域

            for (int attempt = 0; attempt < 3; attempt++)
            {
                // 屏幕坐标 y 向下: 向下的步子比向上的多, 撞到底边被 clamp 截停, 宠物因此多在下方活动
                double dx = side * uniform(-4.0, 4.0);
                double dy = uniform(0.0, 1.0) < 0.7 ? side * uniform(1.0, 3.0) : -side * uniform(0.5, 1.5);
                double tx = std::clamp(curX + dx, (double)areaX, (double)maxX);
                double ty = std::clamp(curY + dy, (double)areaY, (double)maxY);
                double distance = std::hypot(tx - curX, ty - curY);
                if (distance < side * 0.5)
                    continue; // 已经贴底又抽到向下, clamp 后几乎没动, 重抽

                auto now = std::chrono::steady_clock::now();
                double seconds = std::clamp(distance / (side * 0.5), 0.6, 8.0);
                startX = curX, startY = curY, targetX = tx, targetY = ty;
                faceLeft = tx < curX; // 每趟只在起步时定朝向, 走到一半不改, 免得坐标抖动来回翻
                walkStart = now;
                walkEnd = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                    std::chrono::duration<double>(seconds));
                walking = true;
                return;
            }
            nextMoveAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000); // 目标都太近, 原地待机再试
        }

        // 返回 true 表示这一帧在走路(画 walk 贴图)
        bool update(GLFWwindow *window, int side)
        {
            auto now = std::chrono::steady_clock::now();
            if (walking == false)
            {
                if (now < nextMoveAt)
                    return false;
                pick(window, side);
                if (walking == false)
                    return false;
            }
            double total = std::chrono::duration<double>(walkEnd - walkStart).count();
            double t = std::chrono::duration<double>(now - walkStart).count() / total;
            if (t >= 1.0)
            {
                glfwSetWindowPos(window, (int)std::lround(targetX), (int)std::lround(targetY));
                rest(now);
                return false;
            }
            double e = t < 0.5 ? 2 * t * t : 1 - (2 - 2 * t) * (2 - 2 * t) / 2; // easeInOutQuad: 起步加速, 到点减速
            glfwSetWindowPos(window, (int)std::lround(startX + (targetX - startX) * e),
                             (int)std::lround(startY + (targetY - startY) * e));
            return true;
        }
    };
} // namespace

int main()
{
    // 用宽字符命令行: argv 经 ANSI 转换会弄坏中文桌宠目录
    int args = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &args);
    std::filesystem::path directory = L"default";
    std::string session;
    std::filesystem::path cardPath;
    int positional = 0;
    for (int i = 1; i < args; ++i)
    {
        const std::wstring value = argv[i];
        if (value == L"--card" && i + 1 < args)
        {
            cardPath = std::filesystem::path(argv[++i]);
            continue;
        }
        if (positional == 0)
            directory = value;
        else if (positional == 1)
            session.assign(value.begin(), value.end());
        ++positional;
    }
    LocalFree(argv);

    Log logger;
    CharacterCard card;
    bool hasCard = false;
    if (cardPath.empty() == false)
    {
        std::string cardError;
        if (loadCharacterCard(cardPath, card, cardError))
        {
            hasCard = true;
            directory = card.appearance;
        }
        else
        {
            logger.error("Pet", "Character card invalid; using positional assets: " + cardError);
        }
    }
    std::error_code error;
    if (std::filesystem::is_directory(directory, error) == false)
        directory = std::filesystem::path(L"assets") / directory; // 直接运行 pet.exe 时仍按 build/assets/<名字> 找

    const std::wstring characterName = hasCard ? toWide(card.nameUtf8) : std::wstring();
    Graphic graphic(hasCard ? card.nameUtf8.c_str() : "Lingban Pet", logger);
    if (graphic.getStatus() == false)
    {
        return -1;
    }
    Anime anime(graphic, logger, directory);
    if (anime.getStatus() == false)
    {
        return -1;
    }

    GLFWwindow *window = graphic.getWindow();
    const int side = graphic.getSize();
    Chat chat(logger, session); // 后台扫端口找 AI 服务, 找到前桌宠照常跑
    const std::wstring speakerName = hasCard ? characterName : std::wstring(L"桌宠");
    const std::wstring windowTitle = hasCard ? characterName : std::wstring(L"灵伴");
    Dialog dialog(window, logger, [&chat](const std::wstring &text) { return chat.send(text); },
                  speakerName, windowTitle);
    if (dialog.getStatus() == false)
    {
        logger.error("Pet", "Dialog unavailable, double-click will do nothing");
    }
    // 托盘与进程托管都在 platform; 这里只保留 Esc 作为兜底退出
    Wander wander;
    wander.rest(std::chrono::steady_clock::now()); // 启动先站几秒再开始溜达
    bool dragging = false;
    double lastX = 0, lastY = 0;
    unsigned int shownFrame = 0;
    bool shownFlip = false;
    unsigned int shownNext = 0;
    float shownMix = -1.0f;
    bool downBefore = false;
    double pressX = 0, pressY = 0;
    auto pressStart = std::chrono::steady_clock::time_point{};
    auto lastClick = std::chrono::steady_clock::time_point{};
    std::string pendingEmotion;
    std::string activeEmotionAction;
    bool emotionActive = false;
    auto emotionUntil = std::chrono::steady_clock::time_point{};
    while (graphic.shouldClose() == false)
    {
        auto now = std::chrono::steady_clock::now();
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) // 无边框窗口, 留一个退出方式
        {
            break;
        }

        // 窗口只包住角色, 拖动 = 移动窗口; 窗口内坐标要换算回屏幕坐标再求增量
        double mouseX = 0, mouseY = 0;
        glfwGetCursorPos(window, &mouseX, &mouseY);
        int winX = 0, winY = 0;
        glfwGetWindowPos(window, &winX, &winY);
        double screenX = winX + mouseX, screenY = winY + mouseY;
        const bool down = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;

        // 双击桌宠唤出对话框: 抬起时位移小、按住时间短算一次点击, 两次够快就是双击。
        // 放在拖动之前, 这样下面的 pressStart 在本帧就是最新的
        if (down && downBefore == false)
        {
            pressStart = now;
            pressX = screenX, pressY = screenY;
        }
        else if (down == false && downBefore)
        {
            const double moved = std::hypot(screenX - pressX, screenY - pressY);
            const double held = std::chrono::duration<double>(now - pressStart).count();
            if (moved < 4.0 && held < 0.25)
            {
                if (std::chrono::duration<double>(now - lastClick).count() < 0.4)
                {
                    dialog.toggle();
                    lastClick = {}; // 这次双击已用掉, 三击不会再触发一次
                }
                else
                {
                    lastClick = now;
                }
            }
        }
        downBefore = down;

        // 按住够 DRAG_HOLD 才开始拖动: 起拖时以当前光标为基准, 不补这段时间里挪过的位移
        if (dragging == false && down && now - pressStart >= DRAG_HOLD)
        {
            dragging = true;
            wander.walking = false; // 拖动打断溜达
            lastX = screenX, lastY = screenY;
        }

        // 拖动: 窗口跟着光标走
        if (down == false)
        {
            if (dragging)
                wander.rest(now); // 松手后从当前位置重新排下一次溜达
            dragging = false;
        }
        else if (dragging)
        {
            GLFWmonitor *monitor = glfwGetPrimaryMonitor();
            int areaX = 0, areaY = 0, areaW = 0, areaH = 0;
            glfwGetMonitorWorkarea(monitor, &areaX, &areaY, &areaW, &areaH);
            int nextX = std::clamp(winX + (int)(screenX - lastX), areaX, std::max(areaX, areaX + areaW - side));
            int nextY = std::clamp(winY + (int)(screenY - lastY), areaY, std::max(areaY, areaY + areaH - side));
            glfwSetWindowPos(window, nextX, nextY);
            lastX = screenX, lastY = screenY;
        }

        if (dragging == false && dialog.hovered()) // 鼠标停在桌宠或气泡上: 原地待机
            wander.rest(now);

        if (emotionActive && now >= emotionUntil)
        {
            emotionActive = false;
            activeEmotionAction.clear();
            wander.rest(now);
        }

        bool walking = dragging == false && emotionActive == false && wander.update(window, side);
        dialog.follow(); // 气泡和输入框跟着桌宠走
        chat.pump([&](const Chat::Event &event) {
            switch (event.type)
            {
            case Chat::Event::Type::kTextDelta:
                emotionActive = false; // 新回复开始, 收起上一轮情绪
                activeEmotionAction.clear();
                pendingEmotion.clear();
                dialog.replyChunk(event.text);
                break;
            case Chat::Event::Type::kEmotion:
                pendingEmotion = event.emotion;
                break;
            case Chat::Event::Type::kDone:
            {
                dialog.replyEnd();
                if (hasCard)
                {
                    const std::string action =
                        emotionActionFor(card, pendingEmotion.empty() ? "neutral" : pendingEmotion);
                    if (action != "idle" && anime.hasAction(action))
                    {
                        activeEmotionAction = action;
                        emotionActive = true;
                        emotionUntil = now + std::chrono::milliseconds(
                                                 static_cast<long>(anime.actionDurationMs(action)));
                        wander.rest(now);
                    }
                }
                pendingEmotion.clear();
                break;
            }
            case Chat::Event::Type::kError:
                emotionActive = false;
                activeEmotionAction.clear();
                pendingEmotion.clear();
                dialog.replyEnd(); // 回复写到一半出错时先把这行收尾
                dialog.appendNotice(L"桌宠：（" + event.text + L"）");
                break;
            case Chat::Event::Type::kDisconnected:
                emotionActive = false;
                activeEmotionAction.clear();
                pendingEmotion.clear();
                dialog.replyEnd();
                dialog.appendNotice(L"桌宠：（与后端的连接断开，正在重新寻找）");
                break;
            }
        });

        std::string action = dragging ? "drag" : walking ? "walk" : "idle";
        if (emotionActive && dragging == false)
            action = activeEmotionAction; // 拖动 > 情绪 > 溜达 > 待机
        anime.play(action);
        const bool flip = action == "walk" && wander.faceLeft; // 只有走路才转向; 拖动/情绪/待机按素材原图
        const unsigned int frame = anime.update();
        if (frame != shownFrame || flip != shownFlip || anime.nextTexture() != shownNext || anime.mixFactor() != shownMix) // 换帧或换朝向才重绘/回读, 否则白烧 CPU
        {
            shownFrame = frame;
            shownNext = anime.nextTexture();
            shownMix = anime.mixFactor();
            shownFlip = flip;
            graphic.clear();
            graphic.draw(frame, shownNext, shownMix, flip);
            graphic.swapBuffers();
        }
        graphic.pollEvents();
        std::this_thread::sleep_until(now + std::chrono::milliseconds(20));
    }
    return 0;
}