#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// 纯配置解析: 不碰 Log/Windows/GL, 便于测试。
namespace config_ini
{
constexpr int kVersion  = 1;
constexpr int kMaxSteps = 8; // 与 interpolation::maxSteps 保持一致
// [render] cache_frames: 常驻纹理帧数上限, 决定显存峰值
constexpr int kMinCacheFrames     = 4;
constexpr int kMaxCacheFrames     = 4096;
constexpr int kDefaultCacheFrames = 32;

enum class Level
{
    Warning,
    Error,
};

struct Diagnostic
{
    Level level = Level::Warning;
    std::filesystem::path file;
    int line = 0;
    std::string message;
};

struct Action
{
    std::string name;
    std::size_t keys = 0; // 关键帧数, 算默认帧时长用
};

struct Values
{
    int version    = kVersion;
    int steps      = 0; // 0..kMaxSteps
    bool bake      = false;
    int cacheFrames = kDefaultCacheFrames; // 常驻纹理帧数上限(显存 ≈ cacheFrames x 单帧)
    int width      = 0; // 逻辑像素; 0 = 沿用屏幕比例自动
    int height     = 0;
    double scale   = 1.0;
    double fps     = 0; // [animations].fps; 0 = 未配置, 主循环沿用默认 20ms
    std::map<std::string, double> frameMs;
    // [emotions]: 情绪 -> 候选动作名。写多个（逗号分隔）时由 Config 随机挑一个。
    std::map<std::string, std::vector<std::string>> emotionAnimation;
};

struct Result
{
    Values values;
    std::vector<Diagnostic> diagnostics;
    bool hasError() const;
};

Values makeDefaults(const std::vector<Action>& actions);

// 按 files 的顺序合并, 后面的文件覆盖前面的同名键。
Result load(const std::vector<std::filesystem::path>& files,
            const std::vector<Action>& actions);

// INI 数组/区间: "a, b, c" / "1-8,10,12"; 导出供测试。
std::vector<std::string> parseList(const std::string& value);
} // namespace config_ini
