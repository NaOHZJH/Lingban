#include "include/tray.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <utility>

namespace
{
    const wchar_t *TRAY_CLASS = L"LingbanTray";
    const UINT TRAY_CALLBACK = WM_APP + 1;
    const int SETTINGS_ID = 1;
    const int EXIT_ID = 2;
    const int PROACTIVE_ID = 3;
    const int SPEAK_ID = 4;
    const int trayId = 1001;

    HWND trayWindow = nullptr;
    NOTIFYICONDATAW icon{};
    std::function<void()> showSettings;
    std::function<void()> quit; // 置位, 由 platform 的消息循环收尾
    std::function<bool()> proactiveEnabled;
    std::function<void(bool)> toggleProactive;
    std::function<void()> speakNow;

    void showMenu(HWND hwnd)
    {
        POINT point{};
        if (GetCursorPos(&point) == FALSE)
            return;
        HMENU menu = CreatePopupMenu();
        if (menu == nullptr)
            return;
        AppendMenuW(menu, MF_STRING, SETTINGS_ID, L"设置");
        if (toggleProactive)
        {
            const bool enabled = proactiveEnabled ? proactiveEnabled() : true;
            AppendMenuW(menu, MF_STRING | (enabled ? MF_CHECKED : 0), PROACTIVE_ID, L"主动搭话");
        }
        if (speakNow)
            AppendMenuW(menu, MF_STRING, SPEAK_ID, L"现在说一句");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, EXIT_ID, L"退出");
        SetForegroundWindow(hwnd); // 不先抢前台, 点菜单外面时收不起来
        const int command =
            TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, point.x, point.y, 0, hwnd, nullptr);
        DestroyMenu(menu);
        PostMessageW(hwnd, WM_NULL, 0, 0); // 同上, 见 TrackPopupMenu 文档
        if (command == SETTINGS_ID && showSettings)
            showSettings();
        else if (command == PROACTIVE_ID && toggleProactive)
            toggleProactive(proactiveEnabled ? !proactiveEnabled() : false);
        else if (command == SPEAK_ID && speakNow)
            speakNow();
        else if (command == EXIT_ID && quit)
            quit();
    }

    LRESULT CALLBACK trayProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
    {
        if (msg == TRAY_CALLBACK && LOWORD(lparam) == WM_RBUTTONUP)
        {
            showMenu(hwnd);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
} // namespace

Tray::Tray(Log &logger, std::function<void()> onSettings, std::function<void()> onExit,
           std::function<bool()> onProactiveQuery, std::function<void(bool)> onProactiveToggle,
           std::function<void()> onSpeakNow)
{
    showSettings = std::move(onSettings);
    quit = std::move(onExit);
    proactiveEnabled = std::move(onProactiveQuery);
    toggleProactive = std::move(onProactiveToggle);
    speakNow = std::move(onSpeakNow);
    HINSTANCE instance = GetModuleHandleW(nullptr);

    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = trayProc;
    cls.hInstance = instance;
    cls.lpszClassName = TRAY_CLASS;
    RegisterClassExW(&cls); // 已经注册过就算了

    // 隐藏的普通顶层窗口: 不能用 HWND_MESSAGE, 那种窗口没法 SetForegroundWindow
    trayWindow = CreateWindowExW(0, TRAY_CLASS, L"灵伴", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (trayWindow == nullptr)
    {
        logger.error("Tray", "CreateWindowEx failed: " + std::to_string(GetLastError()));
        return;
    }

    icon.cbSize = sizeof(icon);
    icon.hWnd = trayWindow;
    icon.uID = trayId;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = TRAY_CALLBACK;
    icon.hIcon = LoadIconA(nullptr, IDI_APPLICATION); // shortcut: 图标先用系统默认, 要做角色帧图标再换
    lstrcpynW(icon.szTip, L"灵伴", ARRAYSIZE(icon.szTip));
    if (Shell_NotifyIconW(NIM_ADD, &icon) == FALSE)
    {
        logger.error("Tray", "Shell_NotifyIcon(NIM_ADD) failed: " + std::to_string(GetLastError()));
        DestroyWindow(trayWindow);
        trayWindow = nullptr;
        return;
    }
    ready = true;
}

Tray::~Tray()
{
    showSettings = nullptr;
    quit = nullptr;
    proactiveEnabled = nullptr;
    toggleProactive = nullptr;
    speakNow = nullptr;
    if (trayWindow == nullptr)
        return;
    Shell_NotifyIconW(NIM_DELETE, &icon);
    DestroyWindow(trayWindow);
    trayWindow = nullptr;
}
