#include "include/dialog.hpp"
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <windows.h>
#include <dwmapi.h>
#include <algorithm>
#include <chrono>
#include <string>

namespace
{
    const wchar_t *INPUT_CLASS = L"LingbanInput";
    const wchar_t *BUBBLE_CLASS = L"LingbanBubble";
    const int inputId = 1001;
    const int bubbleId = 1002;
    const int maxBubbleLines = 8; // 气泡最高 8 行, 再多就滚动
    const int maxInputLines = 4;  // 输入框最高 4 行, 再多就靠 ES_AUTOVSCROLL 跟着光标走
    const int bubbleAlpha = 210;  // 气泡不透明度 0-255, 越小越透; acrylic 与半透明两条路径共用

    HWND inputWindow = nullptr;
    HWND inputEdit = nullptr;
    HWND bubbleWindow = nullptr;
    HWND bubbleEdit = nullptr;
    HWND petWindow = nullptr;
    HFONT font = nullptr;
    WNDPROC inputEditProcOld = nullptr;
    WNDPROC bubbleEditProcOld = nullptr;
    bool acrylic = false; // 气泡背景: true=系统磨砂, false=layered 半透明
    int lastPetX = 0, lastPetY = 0; // 上次摆放时桌宠的位置, 没动就不用重摆
    bool replyOpen = false; // 当前这段桌宠回复还没写换行
    std::function<SendResult(const std::wstring &)> sendHandler; // Dialog 构造时注入的发送口
    std::chrono::steady_clock::time_point bubbleHideAt;
    bool bubbleAutoHide = false; // 主动搭话的气泡没有输入框时自动收起

    int padPx = 0;         // 内边距(物理像素)
    int lineHeightPx = 0;  // 行高(物理像素)
    int textWidthPx = 0;   // 20 个中文字的宽度
    int bubbleWidthPx = 0; // 气泡控件宽(含滚动条)

    void applyRounded(HWND hwnd, int width, int height, int radius);

    // 未公开的 SetWindowCompositionAttribute: 给窗口加带色调的 acrylic 磨砂
    struct AccentPolicy
    {
        int state;
        int flags;
        unsigned int gradientColor; // 0xAABBGGRR
        int animationId;
    };

    struct CompositionAttribData
    {
        int attribute;
        void *data;
        unsigned long size;
    };

    bool enableAcrylic(HWND hwnd)
    {
        using SetAttr = BOOL(WINAPI *)(HWND, CompositionAttribData *);
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        auto setAttr = user32 ? (SetAttr)GetProcAddress(user32, "SetWindowCompositionAttribute") : nullptr;
        if (setAttr == nullptr)
            return false;
        AccentPolicy policy{4 /*ACCENT_ENABLE_ACRYLICBLURBEHIND*/, 2, ((unsigned int)bubbleAlpha << 24) | 0x00FFFFFFu, 0};
        CompositionAttribData data{19 /*WCA_ACCENT_POLICY*/, &policy, sizeof(policy)};
        return setAttr(hwnd, &data) != FALSE;
    }

    // 系统「透明效果」关闭时 DWM 材质会被画成纯色, 这种情况直接走 layered 半透明
    bool transparencyEnabled()
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                          KEY_READ, &key) != ERROR_SUCCESS)
            return true;
        DWORD value = 1, size = sizeof(value), type = 0;
        RegQueryValueExW(key, L"EnableTransparency", nullptr, &type, (BYTE *)&value, &size);
        RegCloseKey(key);
        return value != 0;
    }

    void hideAll()
    {
        bubbleAutoHide = false;
        ShowWindow(bubbleWindow, SW_HIDE);
        ShowWindow(inputWindow, SW_HIDE);
    }

    void cancelBubbleAutoHide() { bubbleAutoHide = false; }

    void growBubble()
    {
        const int lines = (int)SendMessageW(bubbleEdit, EM_GETLINECOUNT, 0, 0);
        const int visible = std::min(lines, maxBubbleLines);
        const int height = visible * lineHeightPx + padPx * 2;
        RECT rect{};
        GetWindowRect(bubbleWindow, &rect);
        if (rect.bottom - rect.top == height)
            return;
        // 底边固定, 向上长高; 子控件跟着窗口长, 圆角(region 回退路径)也要重建
        SetWindowPos(bubbleWindow, HWND_TOPMOST, rect.left, rect.bottom - height, rect.right - rect.left, height,
                     SWP_NOACTIVATE);
        SetWindowPos(bubbleEdit, nullptr, 0, 0, bubbleWidthPx, height - padPx * 2,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        applyRounded(bubbleWindow, rect.right - rect.left, height, padPx);
        InvalidateRect(bubbleEdit, nullptr, TRUE); // 向上长高露出的新区域可能是旧字迹, 整块重画
        UpdateWindow(bubbleEdit);
    }

    // 往气泡末尾插文本(不带换行): 整行和流式片段都走这里
    void insertText(const std::wstring &text)
    {
        SendMessageW(bubbleEdit, EM_SETREADONLY, FALSE, 0); // 只读框不接受 EM_REPLACESEL, 插入前临时解锁
        const int length = GetWindowTextLengthW(bubbleEdit);
        SendMessageW(bubbleEdit, EM_SETSEL, (WPARAM)length, (LPARAM)length);
        SendMessageW(bubbleEdit, EM_REPLACESEL, FALSE, (LPARAM)text.c_str());
        SendMessageW(bubbleEdit, EM_SCROLLCARET, 0, 0);
        SendMessageW(bubbleEdit, EM_SETREADONLY, TRUE, 0);
        growBubble();
        // 高度没变时 growBubble 提前返回; layered 窗口的增量改动会留残影, 这里整块刷一次
        InvalidateRect(bubbleEdit, nullptr, TRUE);
        UpdateWindow(bubbleEdit);
    }

    void append(const std::wstring &line) { insertText(line + L"\r\n"); }

    void placeInput();
    void placeBubble();
    void growInput();

    void showBubble()
    {
        if (IsWindowVisible(bubbleWindow) != FALSE)
            return;
        placeBubble();
        ShowWindow(bubbleWindow, SW_SHOWNOACTIVATE);
    }

    // 本地提示行: 错误、断线这类不是模型回复的内容
    void notifyLine(const std::wstring &line)
    {
        showBubble();
        append(line);
    }

    void send()
    {
        const int length = GetWindowTextLengthW(inputEdit);
        if (length <= 0 || sendHandler == nullptr)
            return;
        std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
        const int copied = GetWindowTextW(inputEdit, text.data(), length + 1);
        text.resize(static_cast<std::size_t>(copied));
        const SendResult result = sendHandler(text);
        if (result == SendResult::kNotConnected)
        {
            notifyLine(L"桌宠：（正在寻找后端服务，稍后再发一次）");
            return; // 输入保留, 连上后直接重发
        }
        if (result == SendResult::kBusy)
        {
            notifyLine(L"桌宠：（还在回复上一条，请稍候）");
            return;
        }
        if (result != SendResult::kSent)
            return; // 校验失败的细节由 kError 事件给出, 不在这里重复提示
        showBubble();
        cancelBubbleAutoHide();
        append(L"你：" + text);
        SetWindowTextW(inputEdit, L"");
        growInput(); // WM_SETTEXT 不一定发 EN_CHANGE, 自己把输入窗收回一行
    }


    // 输入窗: 白色圆角, 整块客户区就是输入框
    LRESULT CALLBACK inputWindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
    {
        switch (msg)
        {
        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wparam, RGB(0, 0, 0));
            SetBkColor((HDC)wparam, RGB(255, 255, 255));
            return (LRESULT)GetStockObject(WHITE_BRUSH);
        case WM_ERASEBKGND:
        {
            RECT rect;
            GetClientRect(hwnd, &rect);
            FillRect((HDC)wparam, &rect, (HBRUSH)GetStockObject(WHITE_BRUSH));
            return 1;
        }
        case WM_COMMAND:
            if (LOWORD(wparam) == inputId && HIWORD(wparam) == EN_CHANGE)
            {
                growInput(); // 折行变了, 输入窗跟着长高/缩回
                return 0;
            }
            break;
        case WM_CLOSE:
            hideAll();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    // 气泡窗: 磨砂时不刷背景(DWM 材质透出), 半透明时刷白底 + 整窗 alpha
    LRESULT CALLBACK bubbleWindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
    {
        switch (msg)
        {
        case WM_CTLCOLORSTATIC:
            SetTextColor((HDC)wparam, RGB(0, 0, 0));
            SetBkMode((HDC)wparam, TRANSPARENT);
            return (LRESULT)(acrylic ? GetStockObject(HOLLOW_BRUSH) : GetStockObject(WHITE_BRUSH));
        case WM_ERASEBKGND:
        {
            if (acrylic)
                return 1;
            RECT rect;
            GetClientRect(hwnd, &rect);
            FillRect((HDC)wparam, &rect, (HBRUSH)GetStockObject(WHITE_BRUSH));
            return 1;
        }
        case WM_CLOSE:
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    // 输入框: Enter 发送, Ctrl+Enter 强制换行, Esc 收起
    LRESULT CALLBACK inputEditProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
    {
        if (msg == WM_KEYDOWN && wparam == VK_RETURN)
        {
            if (GetKeyState(VK_CONTROL) < 0)
                SendMessageW(hwnd, EM_REPLACESEL, TRUE, (LPARAM)L"\r\n"); // 强制换行
            else
                send();
            return 0;
        }
        if (msg == WM_CHAR && wparam == VK_RETURN)
            return 0; // Enter 已在 WM_KEYDOWN 处理过, 别让 Edit 控件再响一声
        if (msg == WM_KEYDOWN && wparam == VK_ESCAPE)
        {
            hideAll();
            return 0;
        }
        return CallWindowProcW(inputEditProcOld, hwnd, msg, wparam, lparam);
    }

    // 气泡框: layered 窗口上的增量滚动会留下上一次的字迹(看起来像两行叠在一起), 滚动后整块重画
    LRESULT CALLBACK bubbleEditProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
    {
        const LRESULT result = CallWindowProcW(bubbleEditProcOld, hwnd, msg, wparam, lparam);
        if (msg == WM_VSCROLL || msg == WM_MOUSEWHEEL || msg == WM_KEYDOWN)
        {
            InvalidateRect(hwnd, nullptr, TRUE);
            UpdateWindow(hwnd);
        }
        return result;
    }

    // 贴着桌宠下方放输入窗, 放不下就放上方
    void placeInput()
    {
        RECT pet{}, self{};
        GetWindowRect(petWindow, &pet);
        GetWindowRect(inputWindow, &self);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(MonitorFromWindow(petWindow, MONITOR_DEFAULTTONEAREST), &info))
            return;
        const int width = self.right - self.left, height = self.bottom - self.top;
        int x = (int)pet.left + ((int)(pet.right - pet.left) - width) / 2;
        int y = (int)pet.bottom + 8;
        if (y + height > info.rcWork.bottom)
            y = (int)pet.top - height - 8;
        x = std::clamp(x, (int)info.rcWork.left, std::max((int)info.rcWork.left, (int)info.rcWork.right - width));
        y = std::clamp(y, (int)info.rcWork.top, std::max((int)info.rcWork.top, (int)info.rcWork.bottom - height));
        SetWindowPos(inputWindow, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    }

    // 气泡贴在桌宠侧边: 优先右边, 右边放不下换左边, 垂直与桌宠居中
    void placeBubble()
    {
        RECT pet{}, self{};
        GetWindowRect(petWindow, &pet);
        GetWindowRect(bubbleWindow, &self);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(MonitorFromWindow(petWindow, MONITOR_DEFAULTTONEAREST), &info))
            return;
        const int width = self.right - self.left, height = self.bottom - self.top;
        int x = (int)pet.right + 8;
        if (x + width > (int)info.rcWork.right)
            x = (int)pet.left - width - 8;
        int y = (int)pet.top + ((int)(pet.bottom - pet.top) - height) / 2;
        x = std::clamp(x, (int)info.rcWork.left, std::max((int)info.rcWork.left, (int)info.rcWork.right - width));
        y = std::clamp(y, (int)info.rcWork.top, std::max((int)info.rcWork.top, (int)info.rcWork.bottom - height));
        SetWindowPos(bubbleWindow, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    }

    // 输入框折行后按行数长高(封顶 maxInputLines), 再重新贴回桌宠
    void growInput()
    {
        const int lines = std::min((int)SendMessageW(inputEdit, EM_GETLINECOUNT, 0, 0), maxInputLines);
        const int height = lines * lineHeightPx + padPx * 2;
        RECT rect{};
        GetWindowRect(inputWindow, &rect);
        if (rect.bottom - rect.top == height)
            return;
        SetWindowPos(inputWindow, HWND_TOPMOST, rect.left, rect.top, rect.right - rect.left, height,
                     SWP_NOACTIVATE);
        SetWindowPos(inputEdit, nullptr, padPx, padPx, textWidthPx, height - padPx * 2,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        applyRounded(inputWindow, rect.right - rect.left, height, padPx);
        placeInput();
    }

    // 圆角: Win11 用 DWM 抗锯齿圆角, 失败退回 region(硬边)
    void applyRounded(HWND hwnd, int width, int height, int radius)
    {
        const DWORD corner = 2; // DWMWCP_ROUND
        if (FAILED(DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner))))
            SetWindowRgn(hwnd, CreateRoundRectRgn(0, 0, width + 1, height + 1, radius * 2, radius * 2), TRUE);
    }
} // namespace

Dialog::Dialog(GLFWwindow *window, Log &logger, std::function<SendResult(const std::wstring &)> sender)
{
    sendHandler = std::move(sender);
    petWindow = glfwGetWin32Window(window);
    const UINT dpi = GetDpiForWindow(petWindow);
    HINSTANCE instance = GetModuleHandleW(nullptr);

    font = CreateFontW(-MulDiv(14, (int)dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                       L"Microsoft YaHei");
    if (font == nullptr)
    {
        logger.error("Dialog", "CreateFont failed: " + std::to_string(GetLastError()));
        return;
    }

    // 一行 20 个中文: 量实际字宽, DPI/字体变化都成立
    HDC dc = GetDC(nullptr);
    HGDIOBJ oldFont = SelectObject(dc, font);
    SIZE glyph{};
    GetTextExtentPoint32W(dc, L"中", 1, &glyph);
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc, &metrics);
    SelectObject(dc, oldFont);
    ReleaseDC(nullptr, dc);

    padPx = MulDiv(10, (int)dpi, 96);
    lineHeightPx = metrics.tmHeight;
    textWidthPx = glyph.cx * 20;
    bubbleWidthPx = textWidthPx + GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) + 6; // 滚动条 + 编辑控件内部边距

    acrylic = transparencyEnabled();

    WNDCLASSEXW inputCls{};
    inputCls.cbSize = sizeof(inputCls);
    inputCls.lpfnWndProc = inputWindowProc;
    inputCls.hInstance = instance;
    inputCls.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    inputCls.lpszClassName = INPUT_CLASS;
    RegisterClassExW(&inputCls);

    WNDCLASSEXW bubbleCls{};
    bubbleCls.cbSize = sizeof(bubbleCls);
    bubbleCls.lpfnWndProc = bubbleWindowProc;
    bubbleCls.hInstance = instance;
    bubbleCls.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    bubbleCls.lpszClassName = BUBBLE_CLASS;
    if (acrylic == false)
        bubbleCls.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    RegisterClassExW(&bubbleCls);

    const int inputWidth = textWidthPx + padPx * 2;
    const int inputHeight = lineHeightPx + padPx * 2;
    const int bubbleWindowWidth = bubbleWidthPx + padPx * 2;

    // 任务栏/Alt+Tab 只收无主顶层窗口: 与桌宠窗口一样标成 tool window (见 graphic.cpp)
    const DWORD dialogStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    inputWindow = CreateWindowExW(dialogStyle, INPUT_CLASS, L"灵伴", WS_POPUP, 0, 0, inputWidth, inputHeight, nullptr,
                                  nullptr, instance, nullptr);
    // layered 必须在创建时就带上(本机实测显示后再加样式不生效)
    bubbleWindow = CreateWindowExW(dialogStyle | (acrylic ? 0 : WS_EX_LAYERED), BUBBLE_CLASS, L"灵伴",
                                   WS_POPUP, 0, 0, bubbleWindowWidth, inputHeight, nullptr, nullptr, instance, nullptr);
    if (inputWindow == nullptr || bubbleWindow == nullptr)
    {
        logger.error("Dialog", "CreateWindowEx failed: " + std::to_string(GetLastError()));
        return;
    }

    inputEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL, padPx, padPx,
                                textWidthPx, lineHeightPx, inputWindow, (HMENU)inputId, instance, nullptr);
    bubbleEdit = CreateWindowExW(0, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                                 padPx, padPx, bubbleWidthPx, lineHeightPx, bubbleWindow, (HMENU)bubbleId, instance,
                                 nullptr);
    if (inputEdit == nullptr || bubbleEdit == nullptr)
    {
        logger.error("Dialog", "CreateWindowEx(EDIT) failed: " + std::to_string(GetLastError()));
        return;
    }
    SendMessageW(inputEdit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(bubbleEdit, WM_SETFONT, (WPARAM)font, TRUE);
    // 去掉内部边距, 保证 20 字正好一行(输入框靠它折行, 气泡靠它不提前折行)
    SendMessageW(inputEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, 0));
    SendMessageW(bubbleEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, 0));
    inputEditProcOld = (WNDPROC)SetWindowLongPtrW(inputEdit, GWLP_WNDPROC, (LONG_PTR)inputEditProc);
    bubbleEditProcOld = (WNDPROC)SetWindowLongPtrW(bubbleEdit, GWLP_WNDPROC, (LONG_PTR)bubbleEditProc);

    applyRounded(inputWindow, inputWidth, inputHeight, padPx);
    applyRounded(bubbleWindow, bubbleWindowWidth, inputHeight, padPx);

    if (acrylic)
    {
        if (enableAcrylic(bubbleWindow) == false)
        {
            acrylic = false; // 窗口不是 layered, 无法再退半透明, 只能退不透明白底
            logger.warning("Dialog", "Acrylic unavailable, bubble uses solid background");
        }
    }
    else
    {
        SetLayeredWindowAttributes(bubbleWindow, 0, bubbleAlpha, LWA_ALPHA); // 半透明白(见 bubbleAlpha)
    }
    logger.info("Dialog", acrylic ? "Bubble: acrylic" : "Bubble: translucent");

    ready = true;
}

Dialog::~Dialog()
{
    if (bubbleWindow != nullptr)
        DestroyWindow(bubbleWindow);
    if (inputWindow != nullptr)
        DestroyWindow(inputWindow);
    if (font != nullptr)
        DeleteObject(font);
}

void Dialog::toggle()
{
    if (inputWindow == nullptr)
        return;
    if (IsWindowVisible(inputWindow))
    {
        hideAll();
        return;
    }

    cancelBubbleAutoHide(); // 用户打开对话: 气泡作为聊天记录保留
    placeInput();
    ShowWindow(inputWindow, SW_SHOW);
    SetForegroundWindow(inputWindow);
    SetFocus(inputEdit);
    if (SendMessageW(bubbleEdit, WM_GETTEXTLENGTH, 0, 0) > 0) // 有历史消息就把气泡一起摆出来
    {
        placeBubble();
        ShowWindow(bubbleWindow, SW_SHOWNOACTIVATE);
    }
}

void Dialog::follow()
{
    if (bubbleWindow == nullptr)
        return;
    const bool inputVisible = IsWindowVisible(inputWindow) != FALSE;
    const bool bubbleVisible = IsWindowVisible(bubbleWindow) != FALSE;
    if (inputVisible == false && bubbleVisible == false)
        return; // 都收起时不用跟着走
    RECT pet{};
    GetWindowRect(petWindow, &pet);
    if (pet.left == lastPetX && pet.top == lastPetY)
        return; // 桌宠没动; 每帧空摆一次会让 DWM 白重组
    lastPetX = pet.left;
    lastPetY = pet.top;
    if (inputVisible)
        placeInput();
    if (bubbleVisible)
        placeBubble();
}

bool Dialog::hovered()
{
    if (inputWindow == nullptr)
        return false;
    POINT point{};
    if (GetCursorPos(&point) == FALSE)
        return false;
    // layered 窗口按逐像素 alpha 命中, 压在角色的透明区会落到下层窗口; 子控件只认根窗口
    const HWND hit = GetAncestor(WindowFromPoint(point), GA_ROOT);
    return hit == petWindow || hit == inputWindow || hit == bubbleWindow;
}

void Dialog::replyChunk(const std::wstring &text)
{
    if (bubbleEdit == nullptr || text.empty())
        return;
    cancelBubbleAutoHide(); // 正式回复要留在气泡里
    showBubble();
    insertText(replyOpen ? text : L"桌宠：" + text); // 首片段补说话人前缀
    replyOpen = true;
}

void Dialog::replyEnd()
{
    if (bubbleEdit == nullptr || replyOpen == false)
        return;
    replyOpen = false;
    insertText(L"\r\n");
}

void Dialog::appendNotice(const std::wstring &text)
{
    if (bubbleEdit == nullptr)
        return;
    cancelBubbleAutoHide();
    notifyLine(text);
}

void Dialog::say(const std::wstring &text)
{
    if (bubbleEdit == nullptr || text.empty())
        return;
    notifyLine(L"桌宠：" + text);
    bubbleAutoHide = true;
    bubbleHideAt = std::chrono::steady_clock::now() + std::chrono::seconds(10);
}

void Dialog::tick()
{
    if (bubbleAutoHide == false || bubbleWindow == nullptr)
        return;
    if (inputWindow != nullptr && IsWindowVisible(inputWindow))
    {
        bubbleAutoHide = false; // 用户开始聊天, 不再自动收起
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if (hovered()) // 鼠标停在桌宠或气泡上: 等用户离开再收
    {
        bubbleHideAt = now + std::chrono::seconds(2);
        return;
    }
    if (now < bubbleHideAt)
        return;

    bubbleAutoHide = false;
    ShowWindow(bubbleWindow, SW_HIDE);
}

bool Dialog::isOpen()
{
    return inputWindow != nullptr && IsWindowVisible(inputWindow) != FALSE;
}

