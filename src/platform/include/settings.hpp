#pragma once

#include <filesystem>
#include <string>
#include <vector>

// 提供商预设: 界面下拉项与 settings.conf 的 base_url 双向对应, 最后一项是自定义
struct Provider
{
    const wchar_t *name; // 下拉框显示名
    const char *baseUrl; // 空 = 自定义, 由界面填写
    const char *models;  // 预设模型, '\n' 分隔
};

const std::vector<Provider> &providers();

// 设置统一存 Lingban.exe 同目录的 settings.conf:
// [model]/[logging] 由 Python 服务通过 --config 读取, [platform] 段存桌宠选择
struct Settings
{
    std::string baseUrl;
    std::string model;
    std::string apiKey;
    std::string apiKeyEnv; // 旧配置把密钥放环境变量时保留; 有 apiKey 就不写它
    std::string logLevel = "INFO";
    std::filesystem::path pet;               // 当前素材目录(读取时解析为绝对路径; exe 目录内的按相对路径落盘)
    std::vector<std::filesystem::path> pets; // 用户添加过的目录

    std::string snapshot; // 整份 settings.conf 的原始内容, 用于检测外部改动
    std::wstring loadError;

    int providerIndex() const; // 匹配不上返回"自定义"项
};

// 旧 DeepSeek 配置迁移: 规范地址并映射已退役模型; 有变化返回 true
bool migrateLegacyDeepSeek(Settings &settings);

struct SettingsPaths
{
    std::filesystem::path root;     // Lingban.exe 所在目录(构建根目录)
    std::filesystem::path settings; // <root>/settings.conf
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

// 服务能否拿到可用密钥: 明文 api_key, 或 api_key_env 指向的非空环境变量;
// 二者同时存在同样不可用(服务要求互斥)
bool hasUsableApiKey(const Settings& settings);
