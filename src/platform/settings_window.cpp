#include "include/settings_window.hpp"
#include "resource.h"

#include <shlobj.h>

#include <algorithm>
#include <string>
#include <utility>

namespace
{
const wchar_t *WINDOW_CLASS = L"LingbanSettings";
const wchar_t *WINDOW_TITLE = L"灵伴设置";

enum : int
{
    kProvider = 100,
    kModel,
    kKey,
    kBaseUrl,
    kPet,
    kAddPet,
    kSave,
    kCancel,
};

// 逻辑像素布局(按 96dpi 写), 使用时乘上系统 DPI
const int clientWidth = 420;
const int clientHeight = 324;

std::string trim(std::string text)
{
    const auto begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos)
        return {};
    const auto end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1);
}

std::wstring petName(const std::filesystem::path &path)
{
    return path.filename().empty() ? path.wstring() : path.filename().wstring();
}
} // namespace

SettingsWindow::SettingsWindow(Log &logger, SettingsPaths paths, std::filesystem::path assetsDirectory,
                               std::function<void(const Settings &)> onSaved)
    : logger(logger), paths(std::move(paths)), assets(std::move(assetsDirectory)), onSaved(std::move(onSaved))
{
}

SettingsWindow::~SettingsWindow()
{
    if (window != nullptr)
        DestroyWindow(window);
    if (font != nullptr)
        DeleteObject(font);
}

void SettingsWindow::open()
{
    if (window == nullptr)
    {
        create();
        return;
    }
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
}

bool SettingsWindow::create()
{
    HDC screen = GetDC(nullptr);
    dpi = screen != nullptr ? GetDeviceCaps(screen, LOGPIXELSY) : 96;
    if (screen != nullptr)
        ReleaseDC(nullptr, screen);
    if (font == nullptr)
        font = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                           L"Microsoft YaHei UI");

    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = forward;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = WINDOW_CLASS;
    cls.hCursor = LoadCursorA(nullptr, IDC_ARROW); // 窗口类没有定义 UNICODE, IDC_ARROW 是窄宏
    cls.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    // 内嵌图标见 resources/lingban.rc; 资源缺失时保持系统默认
    cls.hIcon = static_cast<HICON>(LoadImageW(cls.hInstance, MAKEINTRESOURCEW(IDI_ICON1), IMAGE_ICON,
                                              GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                                              LR_DEFAULTCOLOR | LR_SHARED));
    cls.hIconSm = static_cast<HICON>(LoadImageW(cls.hInstance, MAKEINTRESOURCEW(IDI_ICON1), IMAGE_ICON,
                                                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                                LR_DEFAULTCOLOR | LR_SHARED));
    if (RegisterClassExW(&cls) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        logger.error("Settings", "RegisterClassEx failed: " + std::to_string(GetLastError()));
        return false;
    }

    RECT rect{0, 0, scale(clientWidth), scale(clientHeight)};
    AdjustWindowRectEx(&rect, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0);
    window = CreateWindowExW(0, WINDOW_CLASS, WINDOW_TITLE, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT,
                             CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr,
                             GetModuleHandleW(nullptr), this);
    if (window == nullptr)
    {
        logger.error("Settings", "CreateWindowEx failed: " + std::to_string(GetLastError()));
        return false;
    }
    buildControls();
    load();
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    return true;
}

int SettingsWindow::scale(int value) const
{
    return MulDiv(value, dpi, 96);
}

void SettingsWindow::setText(int id, const std::wstring &text) const
{
    SetWindowTextW(control(id), text.c_str());
}

std::wstring SettingsWindow::text(int id) const
{
    const HWND child = control(id);
    if (child == nullptr)
        return {};
    const int length = GetWindowTextLengthW(child);
    if (length <= 0)
        return {};
    std::wstring value((std::size_t)length + 1, L'\0');
    GetWindowTextW(child, value.data(), length + 1);
    value.resize((std::size_t)length);
    return value;
}

void SettingsWindow::buildControls()
{
    const auto add = [this](const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id) {
        HWND child = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, scale(x), scale(y), scale(w),
                                     scale(h), window, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(child, WM_SETFONT, (WPARAM)font, TRUE);
    };

    add(L"BUTTON", L"AI 服务设置", BS_GROUPBOX, 12, 10, 396, 168, -1);
    add(L"STATIC", L"提供商", SS_LEFT, 26, 36, 64, 20, -1);
    add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 94, 32, 300, 200, kProvider);
    add(L"STATIC", L"模型", SS_LEFT, 26, 70, 64, 20, -1);
    add(L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL, 94, 66, 300, 200, kModel); // 可编辑: 允许手输模型名
    add(L"STATIC", L"API Key", SS_LEFT, 26, 104, 64, 20, -1);
    add(L"EDIT", L"", WS_BORDER | ES_LEFT | ES_AUTOHSCROLL | ES_PASSWORD, 94, 100, 300, 24, kKey);
    add(L"STATIC", L"接口地址", SS_LEFT, 26, 138, 64, 20, -1);
    add(L"EDIT", L"", WS_BORDER | ES_LEFT | ES_AUTOHSCROLL, 94, 134, 300, 24, kBaseUrl);

    add(L"BUTTON", L"桌宠设置", BS_GROUPBOX, 12, 188, 396, 92, -1);
    add(L"STATIC", L"桌宠形象", SS_LEFT, 26, 214, 64, 20, -1);
    add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 94, 210, 300, 200, kPet);
    add(L"BUTTON", L"添加桌宠文件夹…", BS_PUSHBUTTON, 94, 238, 150, 26, kAddPet);

    add(L"BUTTON", L"保存", BS_PUSHBUTTON, 238, 288, 72, 26, kSave);
    add(L"BUTTON", L"取消", BS_PUSHBUTTON, 318, 288, 72, 26, kCancel);
}

void SettingsWindow::load()
{
    settings = ::load(paths);
    migrateLegacyDeepSeek(settings); // 旧 DeepSeek 地址/模型在界面上直接显示为当前默认，保存后再落盘
    if (!settings.loadError.empty())
        MessageBoxW(window, settings.loadError.c_str(), L"配置读取失败", MB_ICONERROR);
    for (const auto &provider : providers())
        SendDlgItemMessageW(window, kProvider, CB_ADDSTRING, 0, (LPARAM)provider.name);
    selectProvider(settings.providerIndex(), true);
    setText(kModel, toWide(settings.model));
    if (settings.model.empty()) // 新配置默认第一个预设模型, 免得打开设置就是空模型
    {
        wchar_t first[128] = L"";
        if (SendDlgItemMessageW(window, kModel, CB_GETLBTEXT, 0, (LPARAM)first) != CB_ERR)
            setText(kModel, first);
    }
    setText(kKey, toWide(settings.apiKey));
    if (settings.baseUrl.empty() == false)
        setText(kBaseUrl, toWide(settings.baseUrl));

    pets = petDirectories(assets, settings);
    for (const auto &pet : pets)
        SendDlgItemMessageW(window, kPet, CB_ADDSTRING, 0, (LPARAM)petName(pet).c_str());
    const std::filesystem::path current = settings.pet.lexically_normal();
    int selected = 0;
    for (std::size_t i = 0; i < pets.size(); ++i)
        if (pets[i] == current)
            selected = (int)i;
    if (pets.empty() == false)
        SendDlgItemMessageW(window, kPet, CB_SETCURSEL, selected, 0);
}

void SettingsWindow::selectProvider(int index, bool keepModel)
{
    const auto &list = providers();
    if (index < 0 || index >= (int)list.size())
        index = (int)list.size() - 1;
    SendDlgItemMessageW(window, kProvider, CB_SETCURSEL, index, 0);

    SendDlgItemMessageW(window, kModel, CB_RESETCONTENT, 0, 0);
    const std::wstring presets = toWide(list[index].models);
    for (std::size_t start = 0; start < presets.size();)
    {
        const auto newline = presets.find(L'\n', start);
        const std::wstring item =
            presets.substr(start, newline == std::wstring::npos ? std::wstring::npos : newline - start);
        SendDlgItemMessageW(window, kModel, CB_ADDSTRING, 0, (LPARAM)item.c_str());
        if (newline == std::wstring::npos)
            break;
        start = newline + 1;
    }
    if (keepModel == false && presets.empty() == false)
    {
        // 换提供商: 模型名换成该商家的第一个预设, 用户仍可直接输入
        wchar_t first[128] = L"";
        SendDlgItemMessageW(window, kModel, CB_GETLBTEXT, 0, (LPARAM)first);
        setText(kModel, first);
    }

    // 预设提供商的地址只读, 自定义时才可编辑
    const std::wstring url = toWide(list[index].baseUrl);
    if (url.empty() == false)
        setText(kBaseUrl, url);
    SendMessageW(control(kBaseUrl), EM_SETREADONLY, url.empty() ? FALSE : TRUE, 0);
}

void SettingsWindow::browsePet()
{
    BROWSEINFOW info{};
    info.hwndOwner = window;
    info.lpszTitle = L"选择桌宠角色文件夹（需要包含 appearance\\idle 等动作子目录）";
    info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&info);
    if (item == nullptr)
        return;
    wchar_t path[MAX_PATH] = L"";
    const bool resolved = SHGetPathFromIDListW(item, path) != FALSE;
    CoTaskMemFree(item); // 不能再用 item
    if (resolved == false)
        return;

    const std::filesystem::path chosen = std::filesystem::path(path).lexically_normal();
    if (isPetDirectory(chosen) == false)
    {
        MessageBoxW(window, L"这个文件夹里没有 appearance\\idle 之类的动作子目录。", L"不是桌宠素材",
                    MB_ICONWARNING);
        return;
    }
    const auto found = std::find(pets.begin(), pets.end(), chosen);
    const int index = found == pets.end() ? (int)pets.size() : (int)(found - pets.begin());
    if (found == pets.end())
    {
        pets.push_back(chosen);
        SendDlgItemMessageW(window, kPet, CB_ADDSTRING, 0, (LPARAM)petName(chosen).c_str());
    }
    SendDlgItemMessageW(window, kPet, CB_SETCURSEL, index, 0);
}

void SettingsWindow::save()
{
    Settings next = settings;
    next.baseUrl = trim(toUtf8(text(kBaseUrl)));
    next.model = trim(toUtf8(text(kModel)));
    next.apiKey = trim(toUtf8(text(kKey)));
    const int index = (int)SendDlgItemMessageW(window, kPet, CB_GETCURSEL, 0, 0);
    if (index >= 0 && index < (int)pets.size())
        next.pet = pets[(std::size_t)index];

    if (next.baseUrl.empty() || next.model.empty())
    {
        MessageBoxW(window, L"接口地址和模型不能为空。", L"无法保存", MB_ICONWARNING);
        return;
    }
    if (next.pet.empty() || isPetDirectory(next.pet) == false)
    {
        MessageBoxW(window, L"请选择一个有效的桌宠形象。", L"无法保存", MB_ICONWARNING);
        return;
    }
    if (next.apiKey.empty() && next.apiKeyEnv.empty() &&
        MessageBoxW(window, L"API Key 为空，AI 服务将无法启动。仍然保存吗？", L"确认保存",
                    MB_YESNO | MB_ICONWARNING) != IDYES)
        return;

    // 只写回用户添加的目录; build/assets 下的内置素材跟着程序走
    next.pets.clear();
    for (const auto &pet : pets)
        if (pet.parent_path() != assets.lexically_normal())
            next.pets.push_back(pet);

    std::wstring error;
    if (::save(paths, next, error) == false)
    {
        MessageBoxW(window, error.c_str(), L"保存失败", MB_ICONERROR);
        return;
    }
    settings = ::load(paths);
    if (!settings.loadError.empty()) {
        MessageBoxW(window, settings.loadError.c_str(), L"保存后读取失败", MB_ICONERROR);
        return;
    }
    DestroyWindow(window);
    if (onSaved) // 落盘后才重启子进程, 回调里不要再碰窗口
        onSaved(settings);
}

LRESULT CALLBACK SettingsWindow::forward(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE)
    {
        const auto *create = reinterpret_cast<CREATESTRUCTW *>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams);
    }
    auto *self = reinterpret_cast<SettingsWindow *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self != nullptr)
        return self->handle(window, message, wparam, lparam);
    return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT SettingsWindow::handle(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message)
    {
    case WM_COMMAND:
    {
        const int id = LOWORD(wparam);
        const int code = HIWORD(wparam);
        if (id == kProvider && code == CBN_SELCHANGE)
            selectProvider((int)SendDlgItemMessageW(window, kProvider, CB_GETCURSEL, 0, 0), false);
        else if (id == kAddPet && code == BN_CLICKED)
            browsePet();
        else if (id == kSave && code == BN_CLICKED)
            save();
        else if (id == kCancel && code == BN_CLICKED)
            DestroyWindow(window);
        return 0;
    }
    case WM_CTLCOLORSTATIC: // 标签画在灰底上, 不铺白块
        SetBkMode((HDC)wparam, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        this->window = nullptr; // 控件随窗口销毁, 下次打开重建
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}
