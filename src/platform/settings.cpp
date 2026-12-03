#include "settings.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include <nlohmann/json.hpp>

#include <fstream>

namespace
{
std::string trim(const std::string &text)
{
    const auto begin = text.find_first_not_of(" \t");
    if (begin == std::string::npos)
        return {};
    const auto end = text.find_last_not_of(" \t");
    return text.substr(begin, end - begin + 1);
}

std::string escape(const std::string &raw)
{
    std::string out;
    for (const char c : raw)
    {
        switch (c)
        {
        case '\\': out += "\\\\"; break;
        case '"': out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default: out += c; break;
        }
    }
    return out;
}

// 只解析 "带引号的字符串" 这一种值; 返回 false 表示不是字符串, 调用方按原样处理
bool parseQuoted(const std::string &raw, std::string &out)
{
    if (raw.size() < 2 || raw.front() != '"')
        return false;
    out.clear();
    for (std::size_t i = 1; i < raw.size(); ++i)
    {
        const char c = raw[i];
        if (c == '"')
            return true;
        if (c != '\\')
        {
            out += c;
            continue;
        }
        if (++i >= raw.size())
            return false;
        switch (raw[i])
        {
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        default: out += raw[i]; break; // \\ 与 \" 等其余转义都按字面量
        }
    }
    return false;
}

// 宽松读取: 坏行跳过, 缺字段保持默认, 手改坏了也能打开设置界面
void readConfig(const std::filesystem::path &file, Settings &settings)
{
    std::ifstream input(file, std::ios::binary);
    if (input.is_open() == false)
        return;

    std::string section;
    std::string line;
    while (std::getline(input, line))
    {
        if (line.empty() == false && line.back() == '\r')
            line.pop_back();
        const std::string text = trim(line);
        if (text.empty() || text[0] == '#')
            continue;
        if (text[0] == '[')
        {
            const auto close = text.find(']');
            section = trim(text.substr(1, close == std::string::npos ? std::string::npos : close - 1));
            continue;
        }
        const auto equals = text.find('=');
        if (equals == std::string::npos)
            continue;
        const std::string key = trim(text.substr(0, equals));
        const std::string value = trim(text.substr(equals + 1));
        std::string parsed;
        if (parseQuoted(value, parsed) == false)
            parsed = value;
        if (section == "model")
        {
            if (key == "base_url")
                settings.baseUrl = parsed;
            else if (key == "model")
                settings.model = parsed;
            else if (key == "api_key")
                settings.apiKey = parsed;
            else if (key == "api_key_env")
                settings.apiKeyEnv = parsed;
        }
        else if (section == "logging" && key == "level")
        {
            settings.logLevel = parsed;
        }
    }
}

void readState(const std::filesystem::path &file, Settings &settings)
{
    std::ifstream input(file, std::ios::binary);
    if (input.is_open() == false)
        return;
    try
    {
        const nlohmann::json state = nlohmann::json::parse(input);
        if (state.contains("pet") && state["pet"].is_string())
            settings.pet = toWide(state["pet"].get<std::string>());
        if (state.contains("pets") && state["pets"].is_array())
            for (const auto &item : state["pets"])
                if (item.is_string())
                    settings.pets.push_back(toWide(item.get<std::string>()));
    }
    catch (const nlohmann::json::exception &)
    {
    } // 文件坏了当没有, 下次保存覆盖
}
} // namespace

const std::vector<Provider> &providers()
{
    static const std::vector<Provider> list = {
        {L"DeepSeek", "https://api.deepseek.com/v1", "deepseek-chat\ndeepseek-reasoner"},
        {L"OpenAI", "https://api.openai.com/v1", "gpt-4o-mini\ngpt-4o\ngpt-4.1-mini"},
        {L"本地 Ollama", "http://127.0.0.1:11434/v1", "qwen2.5\nllama3.1"},
        {L"自定义", "", ""},
    };
    return list;
}

int Settings::providerIndex() const
{
    const auto &list = providers();
    for (std::size_t i = 0; i + 1 < list.size(); ++i)
        if (baseUrl == list[i].baseUrl)
            return (int)i;
    return (int)list.size() - 1;
}

SettingsPaths resolvePaths()
{
    PWSTR local = nullptr;
    std::filesystem::path root;
    if (SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local) == S_OK && local != nullptr)
        root = std::filesystem::path(local) / L"DesktopPet";
    CoTaskMemFree(local);
    if (root.empty()) // 系统接口失败时退回临时目录, 至少让界面能用
        root = std::filesystem::temp_directory_path() / L"DesktopPet";
    return {root, root / L"config.toml", root / L"platform.json"};
}

Settings load(const SettingsPaths &paths)
{
    Settings settings;
    readConfig(paths.config, settings);
    readState(paths.state, settings);
    return settings;
}

bool save(const SettingsPaths &paths, const Settings &settings, std::wstring &error)
{
    std::error_code ec;
    std::filesystem::create_directories(paths.root, ec);
    if (ec)
    {
        error = L"无法创建目录 " + paths.root.wstring();
        return false;
    }

    {
        // Python 服务只认这一份; api_key 与 api_key_env 必须且只能有一项
        std::ofstream out(paths.config, std::ios::binary | std::ios::trunc);
        if (out.is_open() == false)
        {
            error = L"无法写入 " + paths.config.wstring();
            return false;
        }
        out << "# 由灵伴 platform 设置界面生成\n[model]\n"
            << "base_url = \"" << escape(settings.baseUrl) << "\"\n"
            << "model = \"" << escape(settings.model) << "\"\n";
        if (settings.apiKey.empty() == false)
            out << "api_key = \"" << escape(settings.apiKey) << "\"\n";
        else if (settings.apiKeyEnv.empty() == false)
            out << "api_key_env = \"" << escape(settings.apiKeyEnv) << "\"\n";
        out << "timeout_seconds = 60\n\n[logging]\nlevel = \""
            << escape(settings.logLevel.empty() ? std::string("INFO") : settings.logLevel) << "\"\n";
        if (out.flush().good() == false)
        {
            error = L"无法写入 " + paths.config.wstring();
            return false;
        }
    }

    {
        nlohmann::json state;
        state["pet"] = toUtf8(settings.pet.wstring());
        state["pets"] = nlohmann::json::array();
        for (const auto &pet : settings.pets)
            state["pets"].push_back(toUtf8(pet.wstring()));
        std::ofstream out(paths.state, std::ios::binary | std::ios::trunc);
        if (out.is_open() == false)
        {
            error = L"无法写入 " + paths.state.wstring();
            return false;
        }
        out << state.dump(2) << "\n";
        if (out.flush().good() == false)
        {
            error = L"无法写入 " + paths.state.wstring();
            return false;
        }
    }
    return true;
}

bool isPetDirectory(const std::filesystem::path &directory)
{
    std::error_code ec;
    for (const auto &action : std::filesystem::directory_iterator(directory, ec))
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
