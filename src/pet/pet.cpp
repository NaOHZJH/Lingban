#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "include/anime.hpp"
#include "include/chat.hpp"
#include "include/dialog.hpp"
#include "include/graphic.hpp"
#include "include/proactive.hpp"
#include "include/user_paths.hpp"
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

    // 距最后一次键鼠输入多久(秒)。DWORD 回绕后相减仍然成立。
    double systemIdleSeconds()
    {
        LASTINPUTINFO info{};
        info.cbSize = sizeof(info);
        if (GetLastInputInfo(&info) == FALSE)
            return 0.0;
        return (GetTickCount() - info.dwTime) / 1000.0;
    }

    // 前台窗口完整盖住所在显示器时视为全屏应用; 桌面和任务栏不算。
    bool fullscreenAppActive()
    {
        const HWND foreground = GetForegroundWindow();
        if (foreground == nullptr || IsWindowVisible(foreground) == FALSE || IsIconic(foreground))
            return false;

        unsigned long pid = 0;
        GetWindowThreadProcessId(foreground, &pid);
        if (pid == GetCurrentProcessId())
            return false;

        wchar_t cls[64] = L"";
        GetClassNameW(foreground, cls, 64);
        if (lstrcmpW(cls, L"Progman") == 0 || lstrcmpW(cls, L"WorkerW") == 0 ||
            lstrcmpW(cls, L"Shell_TrayWnd") == 0)
            return false;

        RECT rect{};
        if (GetWindowRect(foreground, &rect) == FALSE)
            return false;
        const HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info) == FALSE)
            return false;

        const RECT &area = info.rcMonitor;
        constexpr int tolerance = 2;
        return rect.left <= area.left + tolerance && rect.top <= area.top + tolerance &&
               rect.right >= area.right - tolerance && rect.bottom >= area.bottom - tolerance;
    }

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
                double dx = unit * uniform(-4.0, 4.0);
                double dy = uniform(0.0, 1.0) < 0.7 ? unit * uniform(1.0, 3.0) : -unit * uniform(0.5, 1.5);
                double tx = std::clamp(curX + dx, (double)areaX, (double)maxX);
                double ty = std::clamp(curY + dy, (double)areaY, (double)maxY);
                double distance = std::hypot(tx - curX, ty - curY);
                if (distance < unit * 0.5)
                    continue; // 已经贴底又抽到向下, clamp 后几乎没动, 重抽

                auto now = std::chrono::steady_clock::now();
                double seconds = std::clamp(distance / (unit * 0.5), 0.6, 8.0);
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
    std::filesystem::path directory = args > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path(L"default");
    std::string session;
    if (args > 2) {
        const std::wstring value = argv[2];
        session.assign(value.begin(), value.end());
    }
    LocalFree(argv);
    std::error_code error;
    if (std::filesystem::is_directory(directory, error) == false)
        directory = std::filesystem::path(L"assets") / directory; // 直接运行 pet.exe 时仍按 build/assets/<角色名> 找

    Log logger;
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

    GLFWwindow *window = graphic.getWindow();
    const int width = graphic.getWidth();
    const int height = graphic.getHeight();
    Chat chat(logger, session); // 后台扫端口找 AI 服务, 找到前桌宠照常跑
    Proactive proactive(logger); // 本地模板阶段: 只决定何时说、说哪句
    std::filesystem::path stateFile;
    try
    {
        stateFile = userDataRoot() / L"platform.json";
    }
    catch (...)
    {
        logger.warning("Pet", "User data directory unavailable; proactive chat uses defaults");
    }
    std::filesystem::file_time_type stateStamp{};
    if (stateFile.empty() == false)
    {
        std::error_code stampError;
        stateStamp = std::filesystem::last_write_time(stateFile, stampError);
        if (stampError)
            stateStamp = std::filesystem::file_time_type{};
        proactive.configure(loadProactivePrefs(stateFile), std::chrono::steady_clock::now());
    }

    Dialog dialog(window, logger, [&chat, &proactive](const std::wstring &text) {
        proactive.userInteracted(std::chrono::steady_clock::now());
        return chat.send(text);
    });
    if (dialog.getStatus() == false)
    {
        logger.error("Pet", "Dialog unavailable, double-click will do nothing");
    }
    // 托盘与进程托管都在 platform; 这里只保留 Esc 作为兜底退出
    Wander wander;
    wander.rest(std::chrono::steady_clock::now()); // 启动先站几秒再开始溜达
    auto nextConfigCheck = std::chrono::steady_clock::now() + std::chrono::seconds(1);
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
    auto pendingTouch = std::chrono::steady_clock::time_point{}; // 单击后等一下, 避免和双击撞车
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
            {
                logger.warning("Pet", "Config reload failed; keeping previous");
                if (dialog.getStatus())
                    dialog.appendNotice(L"桌宠：（配置有误，继续使用上一份）");
            }
            if (stateFile.empty() == false) // 托盘/设置窗口对主动搭话的开关大约 1s 内生效
            {
                std::error_code stampError;
                const auto stamp = std::filesystem::last_write_time(stateFile, stampError);
                if (!stampError && stamp != stateStamp)
                {
                    stateStamp = stamp;
                    proactive.configure(loadProactivePrefs(stateFile), now);
                }
            }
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
                    pendingTouch = {};
                    dialog.toggle();
                    proactive.userInteracted(now);
                    lastClick = {}; // 这次双击已用掉, 三击不会再触发一次
                }
                else
                {
                    lastClick = now;
                    pendingTouch = now; // 等过了双击窗口再算一次单击
                }
            }
        }
        downBefore = down;
        if (pendingTouch != std::chrono::steady_clock::time_point{} &&
            now - pendingTouch > std::chrono::milliseconds(450))
        {
            proactive.userTouched(now);
            pendingTouch = {};
        }

        // 按住够 DRAG_HOLD 才开始拖动: 起拖时以当前光标为基准, 不补这段时间里挪过的位移
        if (dragging == false && down && now - pressStart >= DRAG_HOLD)
        {
            dragging = true;
            pendingTouch = {};
            wander.walking = false; // 拖动打断溜达
            lastX = screenX, lastY = screenY;
        }

        // 拖动: 窗口跟着光标走
        if (down == false)
        {
            if (dragging)
            {
                wander.rest(now); // 松手后从当前位置重新排下一次溜达
                proactive.userTouched(now); // 放下后给一句本地反应
            }
            dragging = false;
        }
        else if (dragging)
        {
            GLFWmonitor *monitor = glfwGetPrimaryMonitor();
            int areaX = 0, areaY = 0, areaW = 0, areaH = 0;
            glfwGetMonitorWorkarea(monitor, &areaX, &areaY, &areaW, &areaH);
            int nextX = std::clamp(winX + (int)(screenX - lastX), areaX, std::max(areaX, areaX + areaW - width));
            int nextY = std::clamp(winY + (int)(screenY - lastY), areaY, std::max(areaY, areaY + areaH - height));
            glfwSetWindowPos(window, nextX, nextY);
            lastX = screenX, lastY = screenY;
        }

        if (dragging == false && dialog.hovered()) // 鼠标停在桌宠或气泡上: 原地待机
            wander.rest(now);

        bool walking = dragging == false && wander.update(window, width, height);
        dialog.follow(); // 气泡和输入框跟着桌宠走
        chat.pump([&dialog](const Chat::Event &event) {
            switch (event.type)
            {
            case Chat::Event::Type::kTextDelta:
                dialog.replyChunk(event.text);
                break;
            case Chat::Event::Type::kDone:
                dialog.replyEnd();
                break;
            case Chat::Event::Type::kError:
                dialog.replyEnd(); // 回复写到一半出错时先把这行收尾
                dialog.appendNotice(L"桌宠：（" + event.text + L"）");
                break;
            case Chat::Event::Type::kDisconnected:
                dialog.replyEnd();
                dialog.appendNotice(L"桌宠：（与后端的连接断开，正在重新寻找）");
                break;
            }
        });

        if (takeProactiveNowRequest()) // 托盘“现在说一句”
            proactive.requestManual(now);

        ProactiveSignals signals;
        signals.dialogOpen = dialog.isOpen() || dragging || down;
        signals.chatBusy = chat.busy();
        signals.fullscreen = fullscreenAppActive();
        signals.systemIdleSeconds = systemIdleSeconds();
        if (const auto line = proactive.tick(now, signals))
            dialog.say(*line);
        dialog.tick(); // 主动搭话的气泡在空闲约 10s 后自动收起

        anime.play(dragging ? "drag" : walking ? "walk" : "idle"); // 拖动 > 溜达 > 待机
        const bool flip = walking && wander.faceLeft; // 只有走路才转向; 拖动和待机按素材原图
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