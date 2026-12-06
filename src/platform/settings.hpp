#pragma once

#include <filesystem>
#include <string>
#include <vector>

// 提供商预设: 界面下拉项与 config.toml 的 base_url 双向对应, 最后一项是自定义
struct Provider
{
    const wchar_t *name; // 下拉框显示名
    const char *baseUrl; // 空 = 自定义, 由界面填写
    const char *models;  // 预设模型, '\n' 分隔
};

const std::vector<Provider> &providers();

// AI 设置存 %LOCALAPPDATA%\DesktopPet\config.toml (Python 服务读同一份),
// 桌宠选择存同目录 platform.json
struct Settings
{
    std::string baseUrl;
    std::string model;
    std::string apiKey;
    std::string apiKeyEnv; // 旧配置把密钥放环境变量时保留; 有 apiKey 就不写它
    std::string logLevel = "INFO";
    std::filesystem::path pet;               // 当前素材目录(绝对路径)
    std::vector<std::filesystem::path> pets; // 用户添加过的目录

    // 角色卡：characterCard 为空表示使用内置人格 + 旧的形象选择。
    std::filesystem::path characterCard; // 解析后的绝对路径
    std::string characterCardRaw;        // config.toml 中的原文
    std::string personaSignature;        // 卡 JSON + 提示词；无效时为 "invalid"
    std::string bundleSignature;         // 人格 + 形象素材
    std::wstring characterError;         // 卡无效时给界面看的提示
    bool characterDirty = false;         // 仅内存：用户本次改过角色卡选择

    std::string configSnapshot;
    std::string stateSnapshot;
    std::wstring loadError;

    int providerIndex() const; // 匹配不上返回"自定义"项
};

struct SettingsPaths
{
    std::filesystem::path root;
    std::filesystem::path config;
    std::filesystem::path state;
};

SettingsPaths resolvePaths();
Settings load(const SettingsPaths &paths);
bool save(const SettingsPaths &paths, const Settings &settings, std::wstring &error);

// 素材目录的判据: 至少一个动作子目录里有 png, 与 Anime 的读取规则一致
bool isPetDirectory(const std::filesystem::path &directory);
std::vector<std::filesystem::path> petDirectories(const std::filesystem::path &assetsDirectory, const Settings &settings);

// 加载角色卡并填充 characterCard/signatures/error；空路径表示内置角色。
bool applyCharacterCard(Settings &settings, const std::filesystem::path &cardPath);

std::string toUtf8(const std::wstring &text);
std::wstring toWide(const std::string &text);

bool serviceSettingsChanged(const Settings& before, const Settings& after);
