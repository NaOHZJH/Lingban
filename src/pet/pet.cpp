#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "include/anime.hpp"
#include "include/behavior.hpp"
#include "include/chat.hpp"
#include "include/dialog.hpp"
#include "include/graphic.hpp"
#include "include/persona_card.hpp"
#include "include/reply_voice.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <random>
#include <string>
#include <utility>

namespace
{
    std::string utf8FromWide(const std::wstring &text)
    {
        if (text.empty())
            return {};
        const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                             nullptr, nullptr);
        if (size <= 0)
            return {};
        std::string out(static_cast<std::size_t>(size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
        return out;
    }

    const std::chrono::milliseconds DRAG_HOLD{20}; // 按住这么久就算拖动; 松开时的单击判定另看位移和时长

    // 这么久没有任何交互且输入框为空: 自动收起输入框与气泡, 立刻恢复游走
    constexpr auto IDLE_CLOSE_DELAY = std::chrono::seconds(30);

    // 一个走路循环迈出去的距离, 用窗口宽度的比例表示（与 DPI / 屏幕缩放无关）。
    // 这个值把「位移」和「腿的摆动」绑定在一起：动画按走过的距离推进而不是按时间，
    // 所以速度多慢、加减速多明显，脚底都不会打滑。
    //   调大 -> 每一步迈得更远、步频更慢；调小 -> 小碎步、步频更快。
    constexpr double WALK_STRIDE_RATIO = 0.51;

    // 无人操作时自己溜达: 待机几秒 -> 缓动走向随机目标 -> 再待机
    struct Wander
    {
        std::mt19937 rng{std::random_device{}()};
        bool walking = false;
        bool faceLeft = false; // walk 贴图朝右, 向左走时镜像
        double startX = 0, startY = 0, targetX = 0, targetY = 0;
        double totalDistance = 0.0; // 这一趟总共要走多远
        double traveledPx = 0.0;    // 已经走了多远, 给走路的距离驱动动画用
        std::chrono::steady_clock::time_point walkStart, walkEnd, nextMoveAt;

        double uniform(double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng); }

        void rest(std::chrono::steady_clock::time_point now)
        {
            walking = false;
            nextMoveAt = now + std::chrono::milliseconds(std::uniform_int_distribution<int>(4000, 12000)(rng));
        }

        void stop() { walking = false; }

        // 空闲超时后要求立刻开始走: 清掉待机计时, 下一帧 pick() 选目标
        void startNow(std::chrono::steady_clock::time_point now)
        {
            walking = false;
            nextMoveAt = now;
        }

        void pick(GLFWwindow *window, int width, int height)
        {
            GLFWmonitor *monitor = glfwGetPrimaryMonitor();
            int areaX = 0, areaY = 0, areaW = 0, areaH = 0;
            if (monitor == nullptr) return;
            glfwGetMonitorWorkarea(monitor, &areaX, &areaY, &areaW, &areaH);
            if (areaW <= 0 || areaH <= 0) return;
            const int maxX = std::max(areaX, areaX + areaW - width), maxY = std::max(areaY, areaY + areaH - height);
            int winX = 0, winY = 0;
            glfwGetWindowPos(window, &winX, &winY);
            const int curX = std::clamp(winX, areaX, maxX), curY = std::clamp(winY, areaY, maxY);
            if (curX != winX || curY != winY)
                glfwSetWindowPos(window, curX, curY); // 显示器配置变过, 先拉回可见区域

            for (int attempt = 0; attempt < 3; attempt++)
            {
                const int unit = std::max(1, std::min(width, height));
                // 屏幕坐标 y 向下: 向下的步子比向上的多, 撞到底边被 clamp 截停, 宠物因此多在下方活动
                double dx = unit * uniform(-3.0, 3.0);
                double dy = uniform(0.0, 1.0) < 0.7 ? unit * uniform(0.8, 2.2) : -unit * uniform(0.4, 1.2);
                double tx = std::clamp(curX + dx, (double)areaX, (double)maxX);
                double ty = std::clamp(curY + dy, (double)areaY, (double)maxY);
                double distance = std::hypot(tx - curX, ty - curY);
                if (distance < unit * 0.5)
                    continue; // 已经贴底又抽到向下, clamp 后几乎没动, 重抽

                auto now = std::chrono::steady_clock::now();
                // 0.22 而不是原来的 0.5: 平均约 84px/s（窗口 392 高），配合 1280ms 的走路循环，
                // 看起来是一步一步挪而不是滑行。提升会让步频跟不上、脚底打滑更明显。
                double seconds = std::clamp(distance / (unit * 0.22), 1.0, 16.0);
                totalDistance = distance;
                traveledPx = 0.0;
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
        bool update(GLFWwindow *window, int width, int height)
        {
            auto now = std::chrono::steady_clock::now();
            if (walking == false)
            {
                if (now < nextMoveAt)
                    return false;
                pick(window, width, height);
                if (walking == false)
                    return false;
            }
            double total = std::chrono::duration<double>(walkEnd - walkStart).count();
            double t = std::chrono::duration<double>(now - walkStart).count() / total;
            if (t >= 1.0)
            {
                glfwSetWindowPos(window, (int)std::lround(targetX), (int)std::lround(targetY));
                traveledPx = totalDistance;
                rest(now);
                return false;
            }
            double e = t < 0.5 ? 2 * t * t : 1 - (2 - 2 * t) * (2 - 2 * t) / 2; // easeInOutQuad: 起步加速, 到点减速
            traveledPx = totalDistance * e;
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
    std::filesystem::path directory = args > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path(L"default");
    std::string session;
    if (args > 2)
        session = utf8FromWide(argv[2]);
    LocalFree(argv);
    std::error_code error;
    if (std::filesystem::is_directory(directory, error) == false)
        directory = std::filesystem::path(L"assets") / directory; // 直接运行 pet.exe 时仍按 build/assets/<角色名> 找

    Log logger;
    PersonaCard persona = loadPersonaCard(directory);
    const std::wstring petName = persona.name; // Chat 会 move 走 persona, 名称先留一份
    Graphic graphic("Lingban Pet", logger);
    if (graphic.getStatus() == false)
    {
        return -1;
    }
    Anime anime(graphic, logger, directory);
    if (anime.getStatus() == false)
    {
        return -1;
    }
    Behavior behavior(logger, directory, anime.actions());

    GLFWwindow *window = graphic.getWindow();
    const int width = graphic.getWidth();
    const int height = graphic.getHeight();
    Chat chat(logger, session, std::move(persona)); // 后台扫端口找 AI 服务, 找到前桌宠照常跑
    ReplyVoice voice(logger);
    Dialog dialog(window, logger, petName, [&chat, &voice](const std::wstring &text) {
        const auto result = chat.send(text);
        if (result == SendResult::kSent)
            voice.stop();
        return result;
    });
    if (dialog.getStatus() == false)
    {
        logger.error("Pet", "Dialog unavailable, double-click will do nothing");
    }
    else if (behavior.hasError())
    {
        logger.warning("Pet", "behavior.conf has errors; using defaults");
    }
    // 托盘与进程托管都在 platform; 这里只保留 Esc 作为兜底退出
    Wander wander;
    wander.rest(std::chrono::steady_clock::now()); // 启动先站几秒再开始溜达
    auto lastInteraction = std::chrono::steady_clock::now();
    Chat::State lastChatState = chat.state();
    bool lastDialogVisible = dialog.visible();
    bool lastDragging = false;
    auto nextConfigCheck = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    bool dragging = false;
    double lastX = 0, lastY = 0;
    bool downBefore = false;
    bool rightDownBefore = false;
    double pressX = 0, pressY = 0;
    auto pressStart = std::chrono::steady_clock::time_point{};
    auto lastClick = std::chrono::steady_clock::time_point{};
    auto clickUntil = std::chrono::steady_clock::time_point{}; // 单击后 click 播到这个时刻
    std::string pendingEmotion;   // 收到情绪帧后, 等回复结束再播放
    std::string emotionAnimation; // 正在播放的情绪动作
    auto emotionUntil = std::chrono::steady_clock::time_point{};
    while (graphic.shouldClose() == false)
    {
        auto now = std::chrono::steady_clock::now();
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) // 无边框窗口, 留一个退出方式
        {
            break;
        }
        if (now >= nextConfigCheck) // card.conf 约 1s 检查一次; 帧/窗口变化重启生效
        {
            nextConfigCheck = now + std::chrono::seconds(1);
            if (anime.reloadConfig() == false)
                logger.warning("Pet", "Config reload failed; keeping previous");
            if (behavior.poll() && behavior.hasError())
                logger.warning("Pet", "behavior.conf reload failed; keeping previous");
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
            clickUntil = {}; // 新的一次按下, 上一次 click 收尾
            lastInteraction = now;
        }
        else if (down == false && downBefore)
        {
            const double moved = std::hypot(screenX - pressX, screenY - pressY);
            const double held = std::chrono::duration<double>(now - pressStart).count();
            if (moved < 4.0 && held < 0.25)
            {
                clickUntil = now + std::chrono::milliseconds(
                                         static_cast<long long>(std::llround(anime.actionMs("click"))));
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

        // 右键: 松开时弹菜单; 按下就弹的话, 同一次右键的松开会被菜单当作选择而立刻关掉
        const bool rightDown = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
        if (rightDown == false && rightDownBefore && dialog.getStatus())
        {
            dialog.showContextMenu();
            lastInteraction = now; // 菜单操作算一次交互, 重置空闲计时
        }
        rightDownBefore = rightDown;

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
            if (monitor)
                glfwGetMonitorWorkarea(monitor, &areaX, &areaY, &areaW, &areaH);
            if (areaW > 0 && areaH > 0)
            {
                int nextX = std::clamp(winX + (int)(screenX - lastX), areaX, std::max(areaX, areaX + areaW - width));
                int nextY = std::clamp(winY + (int)(screenY - lastY), areaY, std::max(areaY, areaY + areaH - height));
                glfwSetWindowPos(window, nextX, nextY);
            }
            lastX = screenX, lastY = screenY;
        }

        const bool clicking = now < clickUntil; // 单击后把 click 完整播一轮
        const bool hovered = dialog.hovered();
        if (dragging == false && hovered) // 鼠标停在桌宠或气泡上: 原地待机
        {
            wander.rest(now);
            lastInteraction = now;
        }

        dialog.follow(); // 气泡和输入框跟着桌宠走
        chat.pump([&dialog, &pendingEmotion, &logger, &voice](const Chat::Event &event) {
            switch (event.type)
            {
            case Chat::Event::Type::kTextDelta:
                dialog.replyChunk(event.text);
                break;
            case Chat::Event::Type::kDone:
            {
                const auto replyText = dialog.replyEnd();
                if (event.completed && !replyText.empty())
                    voice.play(utf8FromWide(replyText));
                if (!event.completed)
                    pendingEmotion.clear();
                break;
            }
            case Chat::Event::Type::kError:
                pendingEmotion.clear();
                dialog.replyEnd(); // 回复写到一半出错时先把这行收尾
                logger.error("Chat", utf8FromWide(event.text));
                break;
            case Chat::Event::Type::kDisconnected:
                pendingEmotion.clear();
                dialog.replyEnd();
                logger.warning("Chat", "backend disconnected; rescanning");
                break;
            case Chat::Event::Type::kEmotion:
                pendingEmotion = event.emotion;
                break;
            }
        });
        std::wstring notice;
        if (chat.takeNotice(notice))
            logger.warning("Chat", utf8FromWide(notice));

        const Chat::State chatState = chat.state();
        if (chatState != lastChatState)
        {
            lastInteraction = now;
            lastChatState = chatState;
        }
        // 回复结束(kDone 后回到 kIdle)才播放情绪, 播完一轮自动恢复
        if (pendingEmotion.empty() == false && chatState == Chat::State::kIdle)
        {
            const std::string action = anime.emotionAction(pendingEmotion);
            pendingEmotion.clear();
            const double ms = action.empty() ? 0.0 : anime.actionMs(action);
            if (ms > 0.0)
            {
                emotionAnimation = action;
                emotionUntil = now + std::chrono::milliseconds(static_cast<long long>(std::llround(ms)));
                wander.rest(now); // 情绪动作期间不漫游, 播完再重新计时
            }
        }
        const bool dialogVisible = dialog.visible();
        if (dialogVisible != lastDialogVisible)
        {
            lastInteraction = now;
            lastDialogVisible = dialogVisible;
        }
        if (dragging != lastDragging)
        {
            lastInteraction = now;
            lastDragging = dragging;
        }

        if (dragging || clicking)
            emotionUntil = {}; // 直接交互优先, 打断情绪动作
        const bool emotionActive = now < emotionUntil && emotionAnimation.empty() == false;

        // 长时间没有交互、输入框为空且不在打字: 收起输入框与气泡, 立即恢复游走
        if (dialog.inputFocused())
            lastInteraction = now;
        const bool idleTimeout = now - lastInteraction >= IDLE_CLOSE_DELAY;
        if (idleTimeout && dialog.hasInput() == false && dialog.inputFocused() == false &&
            chatState == Chat::State::kIdle && emotionActive == false && dialog.anyVisible())
        {
            dialog.closeAll();
            logger.info("Pet", "Idle: bubbles closed, resuming wander");
            wander.startNow(now);
            lastInteraction = now; // 收起后重新计时, 避免每帧重复触发
        }

        bool walking = false;
        std::string animation;
        if (behavior.active())
        {
            BehaviorContext context;
            context.dragging = dragging;
            context.dialogVisible = dialogVisible;
            context.dialogHovered = hovered;
            context.chatState = chatState;
            context.walking = wander.walking;
            context.idle = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastInteraction);
            const BehaviorDecision decision = behavior.tick(context);
            if (dragging)
            {
                animation = "drag";
                wander.stop();
            }
            else if (clicking)
            {
                animation = "click";
                wander.stop();
            }
            else if (emotionActive)
            {
                animation = emotionAnimation;
                wander.stop();
            }
            else
            {
                const bool allowWander = decision.wander && hovered == false;
                if (allowWander)
                    walking = wander.update(window, width, height);
                else
                    wander.stop();
                if (decision.animation.empty() == false)
                    animation = decision.animation;
                else
                    animation = walking ? "walk" : "idle";
            }
        }
        else
        {
            walking = dragging == false && clicking == false && emotionActive == false &&
                      wander.update(window, width, height);
            animation = dragging ? "drag" : clicking ? "click" : emotionActive ? emotionAnimation
                       : walking ? "walk" : "idle";
        }
        anime.play(animation); // 拖动 > 单击 > 溜达 > 待机或 behavior.conf 指定的动作
        const bool flip = walking && wander.faceLeft; // 只有走路才转向; 拖动和待机按素材原图
        // 走路：动画相位按「走过的距离」推进，不再按墙钟。
        // 这样加减速时腿会跟着实际位移快慢走，脚底始终踩在地上；
        // 其它动作照旧按时间推进。
        double walkPhaseMs = -1.0;
        if (walking && animation == "walk" && width > 0)
        {
            const double clipMs = anime.actionMs("walk");
            const double stridePx = width * WALK_STRIDE_RATIO;
            if (clipMs > 0.0 && stridePx > 0.0)
                walkPhaseMs = wander.traveledPx / stridePx * clipMs;
        }
        const unsigned int frame = walkPhaseMs >= 0.0 ? anime.update(walkPhaseMs) : anime.update();
        graphic.present(frame, anime.nextTexture(), anime.mixFactor(), flip);
        graphic.pollEvents();
        const auto tick = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double, std::milli>(anime.tickMs()));
        graphic.waitForNextTick(now + tick);
    }
    return 0;
}
