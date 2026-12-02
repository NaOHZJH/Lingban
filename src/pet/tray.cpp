#include "include/tray.hpp"
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <windows.h>
#include <shellapi.h>
#include <string>

namespace
{
    const wchar_t *TRAY_CLASS = L"LingbanTray";
    const UINT TRAY_CALLBACK = WM_APP + 1;
    const int EXIT_ID = 1;
    const int trayId = 1001;

    HWND trayWindow = nullptr;
    HWND petWindow = nullptr;
    NOTIFYICONDATAW icon{};

    // 右键菜单只有"退出": 选中就把 WM_CLOSE 丢给桌宠窗口, GLFW 收到后 shouldClose
    void showMenu(HWND hwnd)
    {
        POINT point{};
        if (GetCursorPos(&point) == FALSE)
            return;
        HMENU menu = CreatePopupMenu();
        if (menu == nullptr)
            return;
        AppendMenuW(menu, MF_STRING, EXIT_ID, L"退出");
        SetForegroundWindow(hwnd); // 不先抢前台, 点菜单外面时收不起来
        const int command =
            TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, point.x, point.y, 0, hwnd, nullptr);
        DestroyMenu(menu);
        PostMessageW(hwnd, WM_NULL, 0, 0); // 同上, 见 TrackPopupMenu 文档
        if (command == EXIT_ID)
            PostMessageW(petWindow, WM_CLOSE, 0, 0);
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

Tray::Tray(GLFWwindow *window, Log &logger)
{
    petWindow = glfwGetWin32Window(window);
    HINSTANCE instance = GetModuleHandleW(nullptr);

    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = trayProc;
    cls.hInstance = instance;
    cls.lpszClassName = TRAY_CLASS;
    RegisterClassExW(&cls);

    // 隐藏的普通顶层窗口: 消息由 glfwPollEvents 派发。
    // 不能用 HWND_MESSAGE, 那种窗口没法 SetForegroundWindow, 菜单点外面收不起来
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
    if (trayWindow == nullptr)
        return;
    Shell_NotifyIconW(NIM_DELETE, &icon);
    DestroyWindow(trayWindow);
    trayWindow = nullptr;
}
