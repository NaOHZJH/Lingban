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
#include <cstdlib>
#include <string>

namespace
{
    const wchar_t *INPUT_CLASS = L"LingbanInput";
    const wchar_t *BUBBLE_CLASS = L"LingbanBubble";
    const int inputId = 1001;
    const int bubbleId = 1002;
    const int historyId = 1003;
    const int maxBubbleLines = 8;   // 输出气泡最高 8 行, 再多就滚动
    const int maxHistoryLines = 20; // 历史大气泡最高 20 行, 再多就滚动
    const int minHistoryLines = 6;  // 历史大气泡至少 6 行, 看起来是一块独立面板
    const int maxInputLines = 4;    // 输入框最高 4 行, 再多就靠 ES_AUTOVSCROLL 跟着光标走
    const int bubbleAlpha = 210;    // 气泡不透明度 0-255, 越小越透; acrylic 与半透明两条路径共用

    HWND inputWindow = nullptr;
    HWND inputEdit = nullptr;
    HWND bubbleWindow = nullptr; // 输出气泡: 只放最后一次回复
    HWND bubbleEdit = nullptr;
    HWND historyWindow = nullptr; // 历史大气泡: 我：/ <桌宠名>：
    HWND historyEdit = nullptr;
    HWND petWindow = nullptr;
    HFONT font = nullptr;
    WNDPROC inputEditProcOld = nullptr;
    WNDPROC bubbleEditProcOld = nullptr;
    WNDPROC historyEditProcOld = nullptr;
    bool acrylic = false; // 气泡背景: true=系统磨砂, false=layered 半透明
    int lastPetX = 0, lastPetY = 0; // 上次摆放时桌宠的位置, 没动就不用重摆
    bool replyOpen = false; // 当前这段桌宠回复还没结束
    bool outputHidden = false; // 用户手动收起输出气泡; 后续流式片段不再强制弹出
    std::function<SendResult(const std::wstring &)> sendHandler; // Dialog 构造时注入的发送口
    std::wstring petNameText = L"灵伴"; // 历史里的输出前缀
    std::wstring replyBuffer;           // 本轮回复累积, replyEnd 时写入历史
    std::wstring historyText;           // 我：... / <桌宠名>：...

    int padPx = 0;         // 内边距(物理像素)
    int lineHeightPx = 0;  // 行高(物理像素)
    int textWidthPx = 0;   // 20 个中文字的宽度
    int bubbleWidthPx = 0; // 输出气泡控件宽(含滚动条)
    int historyWidthPx = 0; // 历史气泡控件宽(约 40 个中文字, 含滚动条)

    // GetDpiForWindow / GetSystemMetricsForDpi 最低 Windows 10 1607；动态加载，
    // 让 pet.exe 在 Windows 8.1 上也能启动（Win7 仍受 Python/WinHTTP 限制）。
    UINT windowDpi(HWND hwnd)
    {
        using GetDpiForWindowFn = UINT(WINAPI *)(HWND);
        static const auto getDpi = reinterpret_cast<GetDpiForWindowFn>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
        if (getDpi != nullptr)
        {
            const UINT dpi = getDpi(hwnd);
            if (dpi != 0)
                return dpi;
        }
        HDC dc = GetDC(nullptr);
        const UINT dpi = dc != nullptr ? static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSY)) : 96;
        if (dc != nullptr)
            ReleaseDC(nullptr, dc);
        return dpi != 0 ? dpi : 96;
    }

    int metricForDpi(int index, UINT dpi)
    {
        using GetSystemMetricsForDpiFn = int(WINAPI *)(int, UINT);
        static const auto metric = reinterpret_cast<GetSystemMetricsForDpiFn>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi"));
        return metric != nullptr ? metric(index, dpi) : GetSystemMetrics(index);
    }

    // 系统 EDIT 类不带 CS_DBLCLKS, 按两次按下的时间/位移自行判定双击
    struct ClickTracker
    {
        bool down = false;
        DWORD time = 0;
        POINT point{};
    };
    ClickTracker outputClick, historyClick;

    bool consumeDoubleClick(ClickTracker &tracker)
    {
        POINT point{};
        GetCursorPos(&point);
        const DWORD now = GetTickCount();
        const bool doubled = tracker.down && now - tracker.time < 400 &&
                             std::abs(point.x - tracker.point.x) < 4 && std::abs(point.y - tracker.point.y) < 4;
        tracker.down = doubled == false;
        tracker.time = now;
        tracker.point = point;
        return doubled;
    }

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
    [[maybe_unused]] bool transparencyEnabled()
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

    // 按行数长高; 输出气泡从 1 行起, 历史气泡至少 minLines
    void resizeBubble(HWND window, HWND edit, int width, int minLines, int maxLines)
    {
        const int lines = (int)SendMessageW(edit, EM_GETLINECOUNT, 0, 0);
        const int visible = std::max(minLines, std::min(lines, maxLines));
        const int height = visible * lineHeightPx + padPx * 2;
        RECT rect{};
        GetWindowRect(window, &rect);
        if (rect.bottom - rect.top == height)
            return;
        // 底边固定, 向上长高; 子控件跟着窗口长, 圆角(region 回退路径)也要重建
        SetWindowPos(window, HWND_TOPMOST, rect.left, rect.bottom - height, rect.right - rect.left, height,
                     SWP_NOACTIVATE);
        SetWindowPos(edit, nullptr, 0, 0, width, height - padPx * 2, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        applyRounded(window, rect.right - rect.left, height, padPx);
        InvalidateRect(edit, nullptr, TRUE); // 向上长高露出的新区域可能是旧字迹, 整块重画
        UpdateWindow(edit);
    }

    // 往输出气泡末尾插流式片段
    void insertOutput(const std::wstring &text)
    {
        SendMessageW(bubbleEdit, EM_SETREADONLY, FALSE, 0); // 只读框不接受 EM_REPLACESEL, 插入前临时解锁
        const int length = GetWindowTextLengthW(bubbleEdit);
        SendMessageW(bubbleEdit, EM_SETSEL, (WPARAM)length, (LPARAM)length);
        SendMessageW(bubbleEdit, EM_REPLACESEL, FALSE, (LPARAM)text.c_str());
        SendMessageW(bubbleEdit, EM_SCROLLCARET, 0, 0);
        SendMessageW(bubbleEdit, EM_SETREADONLY, TRUE, 0);
        resizeBubble(bubbleWindow, bubbleEdit, bubbleWidthPx, 1, maxBubbleLines);
        // 高度没变时 resizeBubble 提前返回; layered 窗口的增量改动会留残影, 这里整块刷一次
        InvalidateRect(bubbleEdit, nullptr, TRUE);
        UpdateWindow(bubbleEdit);
    }

    // 新一轮回复开始: 清掉上一次输出, 输出气泡只保留最后一次
    void clearOutput()
    {
        SendMessageW(bubbleEdit, EM_SETREADONLY, FALSE, 0);
        SetWindowTextW(bubbleEdit, L"");
        SendMessageW(bubbleEdit, EM_SETREADONLY, TRUE, 0);
        resizeBubble(bubbleWindow, bubbleEdit, bubbleWidthPx, 1, maxBubbleLines);
    }

    void placeInput();
    void placeOutput();
    void placeHistory();
    void growInput();

    void showOutput()
    {
        if (outputHidden || IsWindowVisible(bubbleWindow) != FALSE)
            return;
        placeOutput();
        ShowWindow(bubbleWindow, SW_SHOWNOACTIVATE);
    }

    // 历史内容变化时重写文本; 是否显示由菜单/双击决定
    void refreshHistory()
    {
        if (historyEdit == nullptr)
            return;
        SendMessageW(historyEdit, EM_SETREADONLY, FALSE, 0);
        SetWindowTextW(historyEdit, historyText.empty() ? L"暂无对话" : historyText.c_str());
        SendMessageW(historyEdit, EM_SETREADONLY, TRUE, 0);
        resizeBubble(historyWindow, historyEdit, historyWidthPx, minHistoryLines, maxHistoryLines);
    }

    // 未连接时在输出气泡里直说; 输入框内容保留, 也不写进历史
    void showWarning(const std::wstring &text)
    {
        if (bubbleEdit == nullptr)
            return;
        outputHidden = false;
        clearOutput();
        insertOutput(text);
        replyBuffer.clear();
        replyOpen = false;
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
            showWarning(L"AI 服务未连接，消息未发送。请稍候再试。");
            return;
        }
        if (result != SendResult::kSent)
            return; // 输入保留; 忙碌/校验失败不在气泡里提示
        historyText += L"我：" + text + L"\r\n"; // 输入只进历史, 气泡仍只显示回复
        if (IsWindowVisible(historyWindow))
            refreshHistory();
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
            ShowWindow(hwnd, SW_HIDE);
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
        case WM_LBUTTONDBLCLK:
            if (hwnd == bubbleWindow)
                outputHidden = true;
            ShowWindow(hwnd, SW_HIDE); // 双击气泡单独收起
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
            ShowWindow(inputWindow, SW_HIDE); // 只收输入框, 气泡各自独立
            return 0;
        }
        return CallWindowProcW(inputEditProcOld, hwnd, msg, wparam, lparam);
    }

    // 气泡框: layered 窗口上的增量滚动会留下上一次的字迹; 双击只收起所属气泡
    LRESULT CALLBACK bubbleEditProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
    {
        if (msg == WM_LBUTTONDOWN && consumeDoubleClick(outputClick))
        {
            outputHidden = true;
            ShowWindow(bubbleWindow, SW_HIDE);
        }
        const LRESULT result = CallWindowProcW(bubbleEditProcOld, hwnd, msg, wparam, lparam);
        if (msg == WM_VSCROLL || msg == WM_MOUSEWHEEL || msg == WM_KEYDOWN)
        {
            InvalidateRect(hwnd, nullptr, TRUE);
            UpdateWindow(hwnd);
        }
        return result;
    }

    LRESULT CALLBACK historyEditProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
    {
        if (msg == WM_LBUTTONDOWN && consumeDoubleClick(historyClick))
            ShowWindow(historyWindow, SW_HIDE);
        const LRESULT result = CallWindowProcW(historyEditProcOld, hwnd, msg, wparam, lparam);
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

    // 气泡贴桌宠: preferRight 决定优先侧, 放不下换另一侧, 垂直居中
    void placeBeside(HWND window, bool preferRight)
    {
        RECT pet{}, self{};
        GetWindowRect(petWindow, &pet);
        GetWindowRect(window, &self);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(MonitorFromWindow(petWindow, MONITOR_DEFAULTTONEAREST), &info))
            return;
        const int width = self.right - self.left, height = self.bottom - self.top;
        int x = preferRight ? (int)pet.right + 8 : (int)pet.left - width - 8;
        if (x < info.rcWork.left || x + width > info.rcWork.right)
            x = preferRight ? (int)pet.left - width - 8 : (int)pet.right + 8;
        int y = (int)pet.top + ((int)(pet.bottom - pet.top) - height) / 2;
        x = std::clamp(x, (int)info.rcWork.left, std::max((int)info.rcWork.left, (int)info.rcWork.right - width));
        y = std::clamp(y, (int)info.rcWork.top, std::max((int)info.rcWork.top, (int)info.rcWork.bottom - height));
        SetWindowPos(window, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    }

    void placeOutput() { placeBeside(bubbleWindow, true); }

    // 历史大气泡优先在左侧; 和输出气泡重叠时挪到桌宠上方
    void placeHistory()
    {
        placeBeside(historyWindow, false);
        if (IsWindowVisible(bubbleWindow) == FALSE)
            return;
        RECT output{}, history{};
        GetWindowRect(bubbleWindow, &output);
        GetWindowRect(historyWindow, &history);
        RECT overlap{};
        if (IntersectRect(&overlap, &output, &history) == FALSE)
            return;
        RECT pet{};
        GetWindowRect(petWindow, &pet);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(MonitorFromWindow(petWindow, MONITOR_DEFAULTTONEAREST), &info))
            return;
        const int width = history.right - history.left, height = history.bottom - history.top;
        int x = (int)pet.left + ((int)(pet.right - pet.left) - width) / 2;
        int y = (int)pet.top - height - 8;
        if (y < info.rcWork.top)
            y = (int)pet.bottom + 8;
        x = std::clamp(x, (int)info.rcWork.left, std::max((int)info.rcWork.left, (int)info.rcWork.right - width));
        y = std::clamp(y, (int)info.rcWork.top, std::max((int)info.rcWork.top, (int)info.rcWork.bottom - height));
        SetWindowPos(historyWindow, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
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
        {
            HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, radius * 2, radius * 2);
            if (region && !SetWindowRgn(hwnd, region, TRUE))
                DeleteObject(region); // 成功时系统接管
        }
    }
} // namespace

Dialog::Dialog(GLFWwindow *window, Log &logger, std::wstring petName,
               std::function<SendResult(const std::wstring &)> sender)
{
    sendHandler = std::move(sender);
    if (petName.empty() == false)
        petNameText = std::move(petName);
    petWindow = glfwGetWin32Window(window);
    const UINT dpi = windowDpi(petWindow);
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
    bubbleWidthPx = textWidthPx + metricForDpi(SM_CXVSCROLL, dpi) + 6; // 滚动条 + 编辑控件内部边距
    historyWidthPx = textWidthPx * 2 + metricForDpi(SM_CXVSCROLL, dpi) + 6; // 大气泡约 40 个中文字宽

    acrylic = false; // 走 layered 分支；恢复磨砂时改回 transparencyEnabled()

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
    bubbleCls.style = CS_DBLCLKS; // 双击气泡(空白边距也算)单独收起
    bubbleCls.hInstance = instance;
    bubbleCls.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    bubbleCls.lpszClassName = BUBBLE_CLASS;
    if (acrylic == false)
        bubbleCls.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    RegisterClassExW(&bubbleCls);

    const int inputWidth = textWidthPx + padPx * 2;
    const int inputHeight = lineHeightPx + padPx * 2;
    const int bubbleWindowWidth = bubbleWidthPx + padPx * 2;
    const int historyWindowWidth = historyWidthPx + padPx * 2;
    const int historyHeight = minHistoryLines * lineHeightPx + padPx * 2;

    // 任务栏/Alt+Tab 只收无主顶层窗口: 与桌宠窗口一样标成 tool window (见 graphic.cpp)
    const DWORD dialogStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    inputWindow = CreateWindowExW(dialogStyle, INPUT_CLASS, L"灵伴", WS_POPUP, 0, 0, inputWidth, inputHeight, nullptr,
                                  nullptr, instance, nullptr);
    // layered 必须在创建时就带上(本机实测显示后再加样式不生效)
    bubbleWindow = CreateWindowExW(dialogStyle | (acrylic ? 0 : WS_EX_LAYERED), BUBBLE_CLASS, L"灵伴",
                                   WS_POPUP, 0, 0, bubbleWindowWidth, inputHeight, nullptr, nullptr, instance, nullptr);
    historyWindow = CreateWindowExW(dialogStyle | (acrylic ? 0 : WS_EX_LAYERED), BUBBLE_CLASS, L"灵伴",
                                    WS_POPUP, 0, 0, historyWindowWidth, historyHeight, nullptr, nullptr, instance,
                                    nullptr);
    if (inputWindow == nullptr || bubbleWindow == nullptr || historyWindow == nullptr)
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
    historyEdit = CreateWindowExW(0, L"EDIT", L"",
                                  WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                                  padPx, padPx, historyWidthPx, historyHeight - padPx * 2, historyWindow,
                                  (HMENU)historyId, instance, nullptr);
    if (inputEdit == nullptr || bubbleEdit == nullptr || historyEdit == nullptr)
    {
        logger.error("Dialog", "CreateWindowEx(EDIT) failed: " + std::to_string(GetLastError()));
        return;
    }
    SendMessageW(inputEdit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(bubbleEdit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(historyEdit, WM_SETFONT, (WPARAM)font, TRUE);
    // 去掉内部边距, 保证 20 字正好一行(输入框靠它折行, 气泡靠它不提前折行)
    SendMessageW(inputEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, 0));
    SendMessageW(bubbleEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, 0));
    SendMessageW(historyEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, 0));
    inputEditProcOld = (WNDPROC)SetWindowLongPtrW(inputEdit, GWLP_WNDPROC, (LONG_PTR)inputEditProc);
    bubbleEditProcOld = (WNDPROC)SetWindowLongPtrW(bubbleEdit, GWLP_WNDPROC, (LONG_PTR)bubbleEditProc);
    historyEditProcOld = (WNDPROC)SetWindowLongPtrW(historyEdit, GWLP_WNDPROC, (LONG_PTR)historyEditProc);

    applyRounded(inputWindow, inputWidth, inputHeight, padPx);
    applyRounded(bubbleWindow, bubbleWindowWidth, inputHeight, padPx);
    applyRounded(historyWindow, historyWindowWidth, historyHeight, padPx);

    if (acrylic)
    {
        if (enableAcrylic(bubbleWindow) == false || enableAcrylic(historyWindow) == false)
        {
            acrylic = false; // 窗口不是 layered, 无法再退半透明, 只能退不透明白底
            logger.warning("Dialog", "Acrylic unavailable, bubbles use solid background");
        }
    }
    else
    {
        SetLayeredWindowAttributes(bubbleWindow, 0, bubbleAlpha, LWA_ALPHA);   // 半透明白(见 bubbleAlpha)
        SetLayeredWindowAttributes(historyWindow, 0, bubbleAlpha, LWA_ALPHA);
    }
    logger.info("Dialog", acrylic ? "Bubble: acrylic" : "Bubble: translucent");

    ready = true;
}

Dialog::~Dialog()
{
    if (historyWindow != nullptr)
        DestroyWindow(historyWindow);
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
        ShowWindow(inputWindow, SW_HIDE); // 双击桌宠只收输入框, 气泡各自独立
        return;
    }

    placeInput();
    ShowWindow(inputWindow, SW_SHOW);
    SetForegroundWindow(inputWindow);
    SetFocus(inputEdit);
}

void Dialog::follow()
{
    if (bubbleWindow == nullptr)
        return;
    const bool inputVisible = IsWindowVisible(inputWindow) != FALSE;
    const bool outputVisible = IsWindowVisible(bubbleWindow) != FALSE;
    const bool historyVisible = IsWindowVisible(historyWindow) != FALSE;
    if (inputVisible == false && outputVisible == false && historyVisible == false)
        return; // 都收起时不用跟着走
    RECT pet{};
    GetWindowRect(petWindow, &pet);
    if (pet.left == lastPetX && pet.top == lastPetY)
        return; // 桌宠没动; 每帧空摆一次会让 DWM 白重组
    lastPetX = pet.left;
    lastPetY = pet.top;
    if (inputVisible)
        placeInput();
    if (outputVisible)
        placeOutput();
    if (historyVisible)
        placeHistory();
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
    const bool rawHover = hit == petWindow || hit == inputWindow || hit == bubbleWindow || hit == historyWindow;
    const auto now = std::chrono::steady_clock::now();
    if (rawHover)
    {
        hoverState = true;
        lastHoverSeen = now;
        return true;
    }
    if (hoverState == false)
        return false;

    // 动画帧会改变角色边缘像素的 alpha，逐像素命中在边缘会一帧命中、一帧落空。
    // 光标仍在桌宠窗口矩形内时短暂保持悬停，别让 behavior 的 hover/walk 规则来回切换；
    // 透明角落停太久仍会退出，避免整块矩形都变成永久悬停区。
    RECT pet{};
    if (petWindow != nullptr && GetWindowRect(petWindow, &pet) != FALSE && PtInRect(&pet, point) &&
        now - lastHoverSeen < std::chrono::milliseconds(1000))
        return true;

    // 已经离开桌宠矩形：短暂保留，吸收窗口移动/单帧命中抖动。
    if (now - lastHoverSeen < std::chrono::milliseconds(300))
        return true;
    hoverState = false;
    return false;
}

bool Dialog::visible() const
{
    return inputWindow != nullptr && IsWindowVisible(inputWindow) != FALSE;
}

void Dialog::replyChunk(const std::wstring &text)
{
    if (bubbleEdit == nullptr || text.empty())
        return;
    if (replyOpen == false)
        clearOutput(); // 新一轮: 输出气泡只保留最后一次回复
    showOutput();
    replyBuffer += text;
    insertOutput(text); // 气泡只放桌宠回复本身, 不加说话人前缀
    replyOpen = true;
}

std::wstring Dialog::replyEnd()
{
    if (bubbleEdit == nullptr || replyOpen == false)
        return {};
    replyOpen = false;
    if (replyBuffer.empty() == false)
    {
        historyText.append(petNameText).append(L"：").append(replyBuffer).append(L"\r\n\r\n");
        if (IsWindowVisible(historyWindow))
            refreshHistory();
    }
    std::wstring reply;
    reply.swap(replyBuffer);
    return reply;
}

void Dialog::showHistory()
{
    if (historyEdit == nullptr)
        return;
    refreshHistory();
    placeHistory();
    ShowWindow(historyWindow, SW_SHOWNOACTIVATE);
    const int length = GetWindowTextLengthW(historyEdit);
    SendMessageW(historyEdit, EM_SETSEL, (WPARAM)length, (LPARAM)length);
    SendMessageW(historyEdit, EM_SCROLLCARET, 0, 0);
    InvalidateRect(historyEdit, nullptr, TRUE);
    UpdateWindow(historyEdit);
}

void Dialog::showContextMenu()
{
    if (petWindow == nullptr)
        return;
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr)
        return;
    const bool outputVisible = IsWindowVisible(bubbleWindow) != FALSE;
    const bool historyVisible = IsWindowVisible(historyWindow) != FALSE;
    AppendMenuW(menu, MF_STRING, 1, L"查看历史对话");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 2, outputVisible ? L"输出气泡：隐藏" : L"输出气泡：显示");
    AppendMenuW(menu, MF_STRING, 3, historyVisible ? L"历史气泡：隐藏" : L"历史气泡：显示");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 4, L"隐藏全部气泡");

    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(petWindow); // 不设前台时 TrackPopupMenu 关不掉
    const int command = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor.x, cursor.y, 0,
                                            petWindow, nullptr);
    DestroyMenu(menu);
    PostMessageW(petWindow, WM_NULL, 0, 0);

    if (command == 1)
        showHistory();
    else if (command == 2)
    {
        if (outputVisible)
        {
            outputHidden = true;
            ShowWindow(bubbleWindow, SW_HIDE);
        }
        else
        {
            outputHidden = false;
            showOutput();
        }
    }
    else if (command == 3)
    {
        if (historyVisible)
            ShowWindow(historyWindow, SW_HIDE);
        else
            showHistory();
    }
    else if (command == 4)
        hideBubbles();
}

bool Dialog::hasInput() const
{
    return inputEdit != nullptr && GetWindowTextLengthW(inputEdit) > 0;
}

bool Dialog::inputFocused() const
{
    return inputWindow != nullptr && IsWindowVisible(inputWindow) != FALSE && GetForegroundWindow() == inputWindow;
}

bool Dialog::anyVisible() const
{
    return inputWindow != nullptr && (IsWindowVisible(inputWindow) != FALSE ||
                                      IsWindowVisible(bubbleWindow) != FALSE ||
                                      IsWindowVisible(historyWindow) != FALSE);
}

void Dialog::hideBubbles()
{
    outputHidden = true;
    ShowWindow(bubbleWindow, SW_HIDE);
    ShowWindow(historyWindow, SW_HIDE);
}

void Dialog::closeAll()
{
    ShowWindow(inputWindow, SW_HIDE);
    ShowWindow(bubbleWindow, SW_HIDE);
    ShowWindow(historyWindow, SW_HIDE);
}
