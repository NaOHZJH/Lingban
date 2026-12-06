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

    std::string configSnapshot;
    std::string stateSnapshot;
    std::wstring loadError;

    int providerIndex() const; // 匹配不上返回"自定义"项
};

// 旧 DeepSeek 配置迁移: 规范地址并映射已退役模型; 有变化返回 true
bool migrateLegacyDeepSeek(Settings &settings);

struct SettingsPaths
{
    std::filesystem::path root;
    std::filesystem::path config;
    std::filesystem::path state;
};

SettingsPaths resolvePaths();
Settings load(const SettingsPaths &paths);
bool save(const SettingsPaths &paths, const Settings &settings, std::wstring &error);

// 素材目录的判据: appearance/<动作> 里至少有一张 png, 与 Anime 的读取规则一致
bool isPetDirectory(const std::filesystem::path &directory);
std::vector<std::filesystem::path> petDirectories(const std::filesystem::path &assetsDirectory, const Settings &settings);

std::string toUtf8(const std::wstring &text);
std::wstring toWide(const std::string &text);

bool serviceSettingsChanged(const Settings& before, const Settings& after);
