#include "settings.hpp"
#include "card.hpp"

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
#include <tomlplusplus/toml.hpp>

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
    out.flush();
    if (!out) throw std::runtime_error("Cannot stage settings");
}

void replaceFile(const std::filesystem::path& from, const std::filesystem::path& to)
{
    if (!MoveFileExW(from.wstring().c_str(), to.wstring().c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot replace settings");
}

struct SettingsLock
{
    HANDLE handle;
    explicit SettingsLock(const SettingsPaths& paths) {
        std::filesystem::create_directories(paths.root);
        handle = CreateFileW((paths.root / L"settings.lock").wstring().c_str(), GENERIC_READ | GENERIC_WRITE,
                            0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Settings are busy");
    }
    ~SettingsLock() { CloseHandle(handle); }
};

// Journal remains until both replacements finish. An interrupted save is rolled back on next load.
void recover(const SettingsPaths& paths)
{
    const auto journal = paths.root / L"settings.pending";
    if (!std::filesystem::exists(journal)) return;
    auto metadata = nlohmann::json::parse(bytes(journal));
    for (const auto& [target, name] : std::vector<std::pair<std::filesystem::path, std::string>>{
             {paths.config, "config"}, {paths.state, "state"}}) {
        if (metadata.at(name).get<bool>()) {
            auto backup = paths.root / (name + ".rollback");
            auto staged = paths.root / (name + ".recover");
            writeFile(staged, bytes(backup));
            replaceFile(staged, target);
        } else {
            std::filesystem::remove(target);
        }
    }
    std::filesystem::remove(journal);
    std::error_code ec;
    for (const auto* name : {L"config.rollback", L"state.rollback", L"config.staged", L"state.staged"})
        std::filesystem::remove(paths.root / name, ec);
}

toml::table parseConfig(const std::string& text)
{
    return text.empty() ? toml::table{} : toml::parse(text);
}

void readConfig(const std::filesystem::path& file, Settings& settings)
{
    settings.configSnapshot = bytes(file);
    auto table = parseConfig(settings.configSnapshot);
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

    // 角色卡配置单独防御式解析：坏卡只记 characterError，让设置界面仍能打开修复。
    settings.characterCard.clear();
    settings.characterCardRaw.clear();
    settings.personaSignature.clear();
    settings.bundleSignature.clear();
    settings.characterError.clear();
    try
    {
        auto character = table["character"];
        if (character)
        {
            auto* section = character.as_table();
            if (section == nullptr)
            {
                settings.characterError = L"character 必须为表";
                return;
            }
            for (const auto& [key, value] : *section)
                if (key.str() != "card")
                {
                    settings.characterError = L"character 存在未知字段";
                    return;
                }
            const auto value = (*section)["card"].value<std::string>();
            if (value.has_value() == false || value->empty())
            {
                settings.characterError = L"character.card 必须为非空字符串";
                return;
            }
            settings.characterCardRaw = *value;
            std::filesystem::path cardPath = toWide(*value);
            if (cardPath.is_absolute() == false)
                cardPath = file.parent_path() / cardPath;
            std::error_code ec;
            const auto normalized = std::filesystem::weakly_canonical(cardPath, ec);
            if (!ec)
                cardPath = normalized;
            applyCharacterCard(settings, cardPath);
        }
    }
    catch (const std::exception&)
    {
        settings.characterError = L"character 配置无效";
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

bool applyCharacterCard(Settings &settings, const std::filesystem::path &cardPath)
{
    settings.characterError.clear();
    settings.personaSignature.clear();
    settings.bundleSignature.clear();
    if (cardPath.empty())
    {
        settings.characterCard.clear();
        return true;
    }
    settings.characterCard = cardPath;
    CharacterCard card;
    std::string error;
    if (loadCharacterCard(cardPath, card, error) == false)
    {
        settings.characterError = toWide(error);
        settings.personaSignature = "invalid";
        settings.bundleSignature = "invalid";
        return false;
    }
    settings.personaSignature = characterPersonaSignature(cardPath);
    settings.bundleSignature = characterBundleSignature(cardPath);
    return true;
}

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
    try {
        SettingsLock lock(paths);
        recover(paths);
        readConfig(paths.config, settings);
        settings.stateSnapshot = bytes(paths.state);
        readState(paths.state, settings);
    } catch (...) {
        settings.loadError = L"无法读取或恢复设置，请检查配置语法、权限及备份文件；原文件不会被覆盖。";
    }
    return settings;
}

bool serviceSettingsChanged(const Settings& before, const Settings& after)
{
    return before.baseUrl != after.baseUrl || before.model != after.model ||
        before.apiKey != after.apiKey || before.apiKeyEnv != after.apiKeyEnv ||
        before.logLevel != after.logLevel ||
        before.personaSignature != after.personaSignature ||
        parseConfig(before.configSnapshot) != parseConfig(after.configSnapshot);
}

bool save(const SettingsPaths& paths, const Settings& settings, std::wstring& error)
{
    error.clear();
    if (!settings.loadError.empty()) { error = settings.loadError; return false; }
    try {
        SettingsLock lock(paths);
        recover(paths);
        if (bytes(paths.config) != settings.configSnapshot || bytes(paths.state) != settings.stateSnapshot)
            throw std::runtime_error("Settings changed externally");
        auto table = parseConfig(settings.configSnapshot);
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
        // 只有用户本次改过角色卡选择时才改写 [character]；否则保留原文（含损坏段）。
        if (settings.characterDirty)
        {
            if (settings.characterCardRaw.empty())
            {
                table.erase("character");
            }
            else
            {
                if (!table.contains("character")) table.insert("character", toml::table{});
                auto* character = table["character"].as_table();
                if (!character) throw std::runtime_error("Invalid character table");
                character->insert_or_assign("card", settings.characterCardRaw);
            }
        }
        std::ostringstream formatted;
        formatted << table;
        const auto config = table == parseConfig(settings.configSnapshot)
            ? settings.configSnapshot : formatted.str();
        parseConfig(config); // Validate staged TOML before touching either destination.
        nlohmann::json state = settings.stateSnapshot.empty() ? nlohmann::json::object() :
            nlohmann::json::parse(settings.stateSnapshot, nullptr, false);
        if (!state.is_object()) state = nlohmann::json::object();
        state["pet"] = toUtf8(settings.pet.wstring());
        state["pets"] = nlohmann::json::array();
        for (const auto& pet : settings.pets) state["pets"].push_back(toUtf8(pet.wstring()));
        const auto stateText = state.dump(2) + "\n";
        const auto configStage = paths.root / L"config.staged";
        const auto stateStage = paths.root / L"state.staged";
        writeFile(configStage, config);
        writeFile(stateStage, stateText);
        const bool configExists = std::filesystem::exists(paths.config);
        const bool stateExists = std::filesystem::exists(paths.state);
        if (configExists) writeFile(paths.root / L"config.rollback", bytes(paths.config));
        if (stateExists) writeFile(paths.root / L"state.rollback", bytes(paths.state));
        const auto journal = paths.root / L"settings.pending";
        writeFile(paths.root / L"settings.pending.tmp",
                  nlohmann::json{{"config", configExists}, {"state", stateExists}}.dump());
        replaceFile(paths.root / L"settings.pending.tmp", journal);
        try {
            replaceFile(configStage, paths.config);
            replaceFile(stateStage, paths.state);
            std::filesystem::remove(journal);
        } catch (...) {
            recover(paths);
            throw;
        }
        // Backups contain credentials: discard after a successful transaction.
        std::error_code ec;
        std::filesystem::remove(paths.root / L"config.rollback", ec);
        std::filesystem::remove(paths.root / L"state.rollback", ec);
        return true;
    } catch (...) {
        error = L"保存失败：文件被占用、权限不足、配置无效或已被其他程序修改。请重新打开设置；若存在 settings.pending，保留备份以便下次启动恢复。";
        return false;
    }
}

bool isPetDirectory(const std::filesystem::path &directory)
{
    return isPetAppearanceDirectory(directory);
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
