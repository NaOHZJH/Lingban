#include "include/settings.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include <nlohmann/json.hpp>

#include <fstream>
#include <sstream>
#include <stdexcept>

// toml++ v3.4.0 的 operator"" _tpath/_toml 在 Clang 上会触发
// -Wdeprecated-literal-operator；这是 vendored 头文件的写法问题。
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-literal-operator"
#endif
#include <tomlplusplus/toml.hpp>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace
{

std::string bytes(const std::filesystem::path& path)
{
    if (!std::filesystem::exists(path)) return {};
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read settings");
    return {std::istreambuf_iterator<char>(in), {}};
}

void writeFile(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    if (!out) throw std::runtime_error("Cannot stage settings");
}

void replaceFile(const std::filesystem::path& from, const std::filesystem::path& to)
{
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot replace settings");
}

struct SettingsLock
{
    HANDLE handle;
    explicit SettingsLock(const SettingsPaths& paths) {
        std::filesystem::create_directories(paths.root);
        handle = CreateFileW((paths.root / L"settings.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                            0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Settings are busy");
    }
    ~SettingsLock() { CloseHandle(handle); }
};

// 单文件保存: 中断时用 settings.rollback 恢复; 首次保存没有旧文件就删掉半成品
void recover(const SettingsPaths& paths)
{
    const auto journal = paths.root / L"settings.pending";
    if (!std::filesystem::exists(journal)) return;
    const auto backup = paths.root / L"settings.rollback";
    const auto staged = paths.root / L"settings.staged";
    if (std::filesystem::exists(backup)) {
        writeFile(staged, bytes(backup));
        replaceFile(staged, paths.settings);
    } else {
        std::filesystem::remove(paths.settings);
    }
    // 清除标记失败时必须保留备份，否则下次恢复会误判为首次保存。
    std::filesystem::remove(journal);
    std::filesystem::remove(backup);
}

toml::table parseConfig(const std::string& text)
{
    return text.empty() ? toml::table{} : toml::parse(text);
}

// [platform] 里的目录: 位于 exe 目录下时按相对路径落盘, 整个目录搬走也不用改配置
std::filesystem::path resolveStoredPath(const std::string &text, const std::filesystem::path &root)
{
    const std::filesystem::path path = toWide(text);
    return path.is_absolute() ? path : root / path;
}

std::string storePath(const std::filesystem::path &path, const std::filesystem::path &root)
{
    if (path.empty()) return {};
    std::error_code ec;
    const auto relative = std::filesystem::relative(path, root, ec);
    if (!ec && !relative.empty() && *relative.begin() != std::filesystem::path(L".."))
        return toUtf8(relative.wstring());
    return toUtf8(path.wstring()); // 外部目录保持绝对路径
}

// 一次读完整份 settings.conf: [model]/[logging] 给服务, [platform] 给界面
void readSettings(const std::filesystem::path& file, const std::filesystem::path& root, Settings& settings)
{
    settings.snapshot = bytes(file);
    auto table = parseConfig(settings.snapshot);
    const auto get = [&](const char* section, const char* key, std::string fallback = {}) {
        auto node = table[section][key];
        if (!node) return fallback;
        auto value = node.value<std::string>();
        if (!value) throw std::runtime_error("Invalid string setting");
        return *value;
    };
    settings.baseUrl = get("model", "base_url");
    settings.model = get("model", "model");
    settings.apiKey = get("model", "api_key");
    settings.apiKeyEnv = get("model", "api_key_env");
    settings.logLevel = get("logging", "level", "INFO");
    if (const auto pet = table["platform"]["pet"].value<std::string>())
        settings.pet = resolveStoredPath(*pet, root);
    if (const auto* pets = table["platform"]["pets"].as_array())
        for (const auto& item : *pets)
            if (const auto value = item.value<std::string>())
                settings.pets.push_back(resolveStoredPath(*value, root));
}

// 官方地址是 https://api.deepseek.com；旧配置可能带 /v1 或尾斜杠，仍识别为 DeepSeek
bool isDeepSeekBaseUrl(std::string url)
{
    while (!url.empty() && url.back() == '/')
        url.pop_back();
    return url == "https://api.deepseek.com" || url == "https://api.deepseek.com/v1";
}
} // namespace

const std::vector<Provider> &providers()
{
    static const std::vector<Provider> list = {
        {L"DeepSeek", "https://api.deepseek.com", "deepseek-flash\ndeepseek-v4-pro"},
        {L"自定义", "", ""},
    };
    return list;
}

int Settings::providerIndex() const
{
    if (baseUrl.empty())
        return 0; // 新配置默认 DeepSeek, 免得首次打开是空地址
    const auto &list = providers();
    for (std::size_t i = 0; i + 1 < list.size(); ++i)
        if ((i == 0 && isDeepSeekBaseUrl(baseUrl)) || baseUrl == list[i].baseUrl)
            return (int)i;
    return (int)list.size() - 1;
}

bool migrateLegacyDeepSeek(Settings &settings)
{
    if (isDeepSeekBaseUrl(settings.baseUrl) == false)
        return false;

    bool changed = false;
    if (settings.baseUrl != "https://api.deepseek.com")
    {
        settings.baseUrl = "https://api.deepseek.com";
        changed = true;
    }

    std::string model = settings.model;
    if (model == "deepseek-chat" || model == "deepseek-v4-flash")
        model = "deepseek-flash";
    else if (model == "deepseek-reasoner")
        model = "deepseek-v4-pro";
    if (model != settings.model)
    {
        settings.model = std::move(model);
        changed = true;
    }
    return changed;
}

// 旧版把 AI 配置与桌宠选择放在 %LOCALAPPDATA%\DesktopPet; 首次启动搬到构建目录
void migrateLegacy(const SettingsPaths& paths)
{
    std::error_code ec;
    if (std::filesystem::exists(paths.settings, ec))
        return;
    // 只对真实构建目录迁移, 测试用的临时目录不读用户数据
    wchar_t exePath[MAX_PATH] = L"";
    const DWORD exeLength = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    const auto exeDir = std::filesystem::path(std::wstring(exePath, exeLength)).parent_path();
    if (exeDir.empty() || paths.root.lexically_normal() != exeDir.lexically_normal())
        return;
    PWSTR local = nullptr;
    std::filesystem::path legacyRoot;
    if (SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local) == S_OK && local != nullptr)
        legacyRoot = std::filesystem::path(local) / L"DesktopPet";
    CoTaskMemFree(local);
    if (legacyRoot.empty())
        return;
    const auto legacyConfig = legacyRoot / L"config.toml";
    const auto legacyState = legacyRoot / L"platform.json";
    if (!std::filesystem::exists(legacyConfig, ec) && !std::filesystem::exists(legacyState, ec))
        return;

    toml::table table;
    try {
        table = parseConfig(bytes(legacyConfig));
    } catch (...) {
        table = toml::table{};
    }
    if (!table.contains("model")) table.insert("model", toml::table{});
    if (!table.contains("logging")) table.insert("logging", toml::table{});

    toml::table platform;
    try {
        const auto state = nlohmann::json::parse(bytes(legacyState), nullptr, false);
        if (state.is_object()) {
            if (state.contains("pet") && state["pet"].is_string())
                platform.insert_or_assign("pet", state["pet"].get<std::string>());
            toml::array pets;
            if (state.contains("pets") && state["pets"].is_array())
                for (const auto& item : state["pets"])
                    if (item.is_string()) pets.push_back(item.get<std::string>());
            if (!pets.empty()) platform.insert_or_assign("pets", std::move(pets));
        }
    } catch (...) {
    }
    if (!platform.empty()) table.insert_or_assign("platform", std::move(platform));
    std::ostringstream formatted;
    formatted << table;
    writeFile(paths.root / L"settings.staged", formatted.str());
    replaceFile(paths.root / L"settings.staged", paths.settings);
}

SettingsPaths resolvePaths()
{
    wchar_t buffer[MAX_PATH] = L"";
    const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    std::filesystem::path root = std::filesystem::path(std::wstring(buffer, length)).parent_path();
    if (root.empty()) // 极端情况下退回当前目录, 至少让界面能用
        root = std::filesystem::current_path();
    return {root, root / L"settings.conf"};
}

Settings load(const SettingsPaths &paths)
{
    Settings settings;
    try {
        SettingsLock lock(paths);
        recover(paths);
        migrateLegacy(paths);
        readSettings(paths.settings, paths.root, settings);
    } catch (...) {
        settings.loadError = L"无法读取或恢复设置，请检查配置语法、权限及备份文件；原文件不会被覆盖。";
    }
    return settings;
}

bool serviceSettingsChanged(const Settings& before, const Settings& after)
{
    return before.baseUrl != after.baseUrl || before.model != after.model ||
        before.apiKey != after.apiKey || before.apiKeyEnv != after.apiKeyEnv ||
        before.logLevel != after.logLevel || parseConfig(before.snapshot) != parseConfig(after.snapshot);
}

bool save(const SettingsPaths& paths, const Settings& settings, std::wstring& error)
{
    error.clear();
    if (!settings.loadError.empty()) { error = settings.loadError; return false; }
    try {
        SettingsLock lock(paths);
        recover(paths);
        if (bytes(paths.settings) != settings.snapshot)
            throw std::runtime_error("Settings changed externally");
        auto table = parseConfig(settings.snapshot);
        if (!table.contains("model")) table.insert("model", toml::table{});
        if (!table.contains("logging") && settings.logLevel != "INFO") table.insert("logging", toml::table{});
        auto* model = table["model"].as_table();
        auto* logging = table["logging"].as_table();
        if (!model || (table.contains("logging") && !logging)) throw std::runtime_error("Invalid table");
        model->insert_or_assign("base_url", settings.baseUrl);
        model->insert_or_assign("model", settings.model);
        model->erase("api_key");
        model->erase("api_key_env");
        if (!settings.apiKey.empty()) model->insert_or_assign("api_key", settings.apiKey);
        else if (!settings.apiKeyEnv.empty()) model->insert_or_assign("api_key_env", settings.apiKeyEnv);
        if (logging) logging->insert_or_assign("level", settings.logLevel);

        toml::table platform;
        const auto petPath = storePath(settings.pet, paths.root);
        if (!petPath.empty()) platform.insert_or_assign("pet", petPath);
        toml::array pets;
        for (const auto& pet : settings.pets) pets.push_back(storePath(pet, paths.root));
        if (!pets.empty()) platform.insert_or_assign("pets", std::move(pets));
        if (platform.empty()) table.erase("platform");
        else table.insert_or_assign("platform", std::move(platform));

        std::ostringstream formatted;
        formatted << table;
        const auto text = table == parseConfig(settings.snapshot) ? settings.snapshot : formatted.str();
        parseConfig(text); // 落盘前再校验一遍
        writeFile(paths.root / L"settings.staged", text);
        const bool existed = std::filesystem::exists(paths.settings);
        if (existed) writeFile(paths.root / L"settings.rollback", bytes(paths.settings));
        else std::filesystem::remove(paths.root / L"settings.rollback");
        const auto journal = paths.root / L"settings.pending";
        writeFile(paths.root / L"settings.pending.tmp", "{}");
        replaceFile(paths.root / L"settings.pending.tmp", journal);
        try {
            replaceFile(paths.root / L"settings.staged", paths.settings);
            std::filesystem::remove(journal);
        } catch (...) {
            recover(paths);
            throw;
        }
        // 备份里有密钥, 成功后丢掉
        std::error_code ec;
        std::filesystem::remove(paths.root / L"settings.rollback", ec);
        return true;
    } catch (...) {
        error = L"保存失败：文件被占用、权限不足、配置无效或已被其他程序修改。请重新打开设置；若存在 settings.pending，保留备份以便下次启动恢复。";
        return false;
    }
}

bool isPetDirectory(const std::filesystem::path &directory)
{
    std::error_code ec;
    for (const auto &action : std::filesystem::directory_iterator(directory / L"appearance", ec))
    {
        if (action.is_directory() == false)
            continue;
        std::error_code inner;
        for (const auto &file : std::filesystem::directory_iterator(action.path(), inner))
            if (file.is_regular_file() && file.path().extension() == L".png")
                return true;
    }
    return false;
}

std::vector<std::filesystem::path> petDirectories(const std::filesystem::path &assetsDirectory, const Settings &settings)
{
    std::vector<std::filesystem::path> result;
    const auto add = [&result](const std::filesystem::path &path) {
        const std::filesystem::path normalized = path.lexically_normal();
        if (isPetDirectory(normalized) == false)
            return;
        for (const auto &known : result)
            if (known == normalized)
                return;
        result.push_back(normalized);
    };

    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(assetsDirectory, ec))
        if (entry.is_directory())
            add(entry.path());
    for (const auto &path : settings.pets)
        add(path); // 目录被删/挪走后自动从列表消失
    return result;
}

std::string toUtf8(const std::wstring &text)
{
    if (text.empty())
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    if (size <= 0)
        return {};
    std::string out((std::size_t)size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring toWide(const std::string &text)
{
    if (text.empty())
        return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
    if (size <= 0)
        return {};
    std::wstring out((std::size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), size);
    return out;
}

bool hasUsableApiKey(const Settings &settings)
{
    const auto trim = [](const std::string &text) {
        const auto first = text.find_first_not_of(" \t\r\n");
        if (first == std::string::npos)
            return std::string();
        return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
    };
    const std::string key = trim(settings.apiKey);
    const std::string envName = trim(settings.apiKeyEnv);
    if (key.empty() == false && envName.empty() == false)
        return false; // 服务端要求二者互斥
    if (key.empty() == false)
        return true;
    if (envName.empty())
        return false;

    const std::wstring name = toWide(envName);
    const DWORD size = GetEnvironmentVariableW(name.c_str(), nullptr, 0);
    if (size == 0)
        return false;
    std::wstring value(size, L'\0');
    const DWORD written = GetEnvironmentVariableW(name.c_str(), value.data(), size);
    if (written == 0 || written >= size)
        return false;
    value.resize(written);
    return value.find_first_not_of(L" \t\r\n") != std::wstring::npos;
}

