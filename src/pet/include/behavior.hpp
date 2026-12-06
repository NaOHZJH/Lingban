#pragma once

#include "chat.hpp"
#include "config_ini.hpp"
#include "log.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct BehaviorContext
{
    bool dragging         = false;
    bool dialogVisible    = false;
    bool dialogHovered    = false;
    Chat::State chatState = Chat::State::kIdle;
    bool walking          = false;
    std::chrono::milliseconds idle{0};
};

struct BehaviorDecision
{
    std::string animation; // 空 = 由主循环推导 walk/idle
    bool wander = false;
};

// 角色目录下的 behavior.conf：优先级规则表，第一条命中的规则生效。
// 文件缺失或无效时 active() == false，主循环走原有硬编码行为。
class Behavior
{
  public:
    Behavior(Log& logger, const std::filesystem::path& characterDir,
             const std::vector<std::string>& animations);

    bool active() const { return active_; }
    bool poll(); // ~1s 调用一次；文件变化或增删时重读
    BehaviorDecision tick(const BehaviorContext& context) const;
    const std::vector<config_ini::Diagnostic>& diagnostics() const
    {
        return diagnostics_;
    }
    bool hasError() const { return lastError_; }
    int version() const { return version_; }

  private:
    struct Rule
    {
        std::string name;
        int priority = 1000;
        std::optional<bool> dragging;
        std::optional<bool> dialogVisible;
        std::optional<bool> dialogHovered;
        std::optional<bool> chatWaiting;
        std::optional<bool> chatSpeaking;
        std::optional<bool> walking;
        std::optional<int> idleMs;
        std::optional<std::string> hasAnimationCondition;
        std::string animation;
        bool wander = false;
    };

    struct Stamp
    {
        std::filesystem::path path;
        bool exists = false;
        std::filesystem::file_time_type time{};
        std::uintmax_t size                 = 0;
        bool operator==(const Stamp&) const = default;
    };

    bool load();
    Stamp snapshot() const;
    bool matches(const Rule& rule, const BehaviorContext& context) const;
    void logDiagnostics() const;

    Log& logger_;
    std::filesystem::path file_;
    std::set<std::string> animations_;
    std::vector<Rule> rules_;
    std::vector<config_ini::Diagnostic> diagnostics_;
    int version_    = 1;
    bool active_    = false;
    bool lastError_ = false;
    Stamp stamp_;
};
