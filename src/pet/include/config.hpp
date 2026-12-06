#pragma once

#include "config_ini.hpp"
#include "log.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// 角色目录下的 card.conf 为只读默认值；用户覆盖保存在数据目录。
// 解析/校验在 config_ini；这里负责文件定位、覆盖合并与热重载。
class Config
{
  public:
    using Diagnostic = config_ini::Diagnostic;

    struct Action
    {
        std::string name;
        std::size_t keys = 0; // 关键帧数, 算默认帧时长用
    };

    Config(Log& logger, const std::filesystem::path& directory,
           const std::vector<Action>& actions,
           const std::filesystem::path& dataRoot = {});

    double frameMs(const std::string& action) const; // 构造/重载时已算好
    // 情绪动作: [emotions] 映射 -> 同名动作 -> idle; neutral 或无可用动作返回空
    std::string emotionAction(const std::string& emotion) const;
    double tickMs() const; // 主循环间隔: min(20ms, 1000/fps), 未配置 fps 时 20ms
    int getSteps() const { return values.steps; }
    bool getBake() const { return values.bake; }
    int getCacheFrames() const { return values.cacheFrames; } // 常驻纹理帧数上限
    int getWidth() const { return values.width; }   // 0 = 自动
    int getHeight() const { return values.height; } // 0 = 自动
    double getScale() const { return values.scale; }
    int getVersion() const { return values.version; }

    const std::vector<Diagnostic>& getDiagnostics() const { return diagnostics; }
    bool hasError() const { return lastError; }

    struct Poll
    {
        bool changed = false; // 检测到文件变化并尝试重读
        bool success = true;  // 没有 Error；失败时保留上一份配置
    };
    Poll poll(); // 主循环里按需调用, 自己比较 mtime

  private:
    bool load();
    void ensureOverride();
    std::vector<config_ini::Action> configActions() const;
    void logDiagnostics() const;

    struct Stamp
    {
        std::filesystem::path path;
        bool exists = false;
        std::filesystem::file_time_type time{};
        std::uintmax_t size = 0;
        bool operator==(const Stamp&) const = default;
    };
    std::vector<Stamp> snapshot() const;

    Log& logger;
    std::filesystem::path directory;
    std::filesystem::path overrideFile;
    std::vector<Action> actions;
    config_ini::Values values;
    std::vector<Diagnostic> diagnostics;
    bool lastError = false;
    std::vector<Stamp> stamps;
};
