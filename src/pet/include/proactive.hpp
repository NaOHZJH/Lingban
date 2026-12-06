#pragma once

#include "log.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <optional>
#include <random>
#include <string>
#include <vector>

// 客户端偏好: 存在 platform.json 的 "proactive" 对象里。
// 默认开启、中等频率 (每小时 <=2 次, 每天 <=8 次)。
struct ProactivePrefs
{
    bool enabled = true;
    int level = 1; // 0 低 / 1 中 / 2 高

    int perHour() const;
    int perDay() const;
};

// 从 platform.json 读取偏好; 文件缺失、损坏或字段类型不对时返回默认值。
ProactivePrefs loadProactivePrefs(const std::filesystem::path &stateFile);

// 每帧由宿主注入的本地状态。Windows 相关探测放在 pet.cpp, 调度器本身不依赖窗口。
struct ProactiveSignals
{
    bool dialogOpen = false;
    bool chatBusy = false;
    bool fullscreen = false;     // 前台是全屏应用时不说
    double systemIdleSeconds = 0.0; // GetLastInputInfo 的秒数, 判断用户是否离开
};

enum class ProactiveReason
{
    kStartup,
    kIdle,
    kReturn,
    kInteract,
    kManual,
};

// 主动搭话的本地调度器 (阶段 0): 只决定何时说、说哪句本地台词。
// 不访问网络; 后续接协议 v0.2 时, 由宿主把返回的台词换成服务端生成的回复即可。
class Proactive
{
  public:
    using Clock = std::chrono::steady_clock;

    explicit Proactive(Log &logger, unsigned seed = std::random_device{}());

    // 热更新偏好; 从关闭切到开启时重新排期, 同样的设置重复调用不会重置计时。
    void configure(const ProactivePrefs &prefs, Clock::time_point now);

    void userInteracted(Clock::time_point now); // 发消息、打开对话框
    void userTouched(Clock::time_point now);    // 单击/拖动桌宠
    void requestManual(Clock::time_point now);  // 托盘“现在说一句”

    // 主循环每帧调用; 返回要显示的台词时由宿主写进气泡。
    std::optional<std::wstring> tick(Clock::time_point now, const ProactiveSignals &signals);

  private:
    void resetSchedule(Clock::time_point now);
    std::chrono::seconds idleInterval();
    int backoffMultiplier() const;
    bool canSpeak(Clock::time_point now) const;
    std::wstring speak(ProactiveReason reason, Clock::time_point now);
    std::wstring pickLine(ProactiveReason reason);
    void prune(Clock::time_point now);
    void updateIgnored(Clock::time_point now);
    void updatePresence(Clock::time_point now, const ProactiveSignals &signals);

    Log &logger_;
    ProactivePrefs prefs_;
    std::mt19937 rng_;

    Clock::time_point startedAt_{};
    Clock::time_point lastInteraction_{};
    Clock::time_point nextStartupAt_{};
    Clock::time_point nextIdleAt_{};
    Clock::time_point nextInteractionAt_{};
    Clock::time_point responseDeadline_{};
    Clock::time_point lastSpoken_{};

    bool awaitingResponse_ = false;
    int ignored_ = 0;
    bool startupDone_ = false;
    bool returnPending_ = false;
    bool touchPending_ = false;
    bool manualPending_ = false;
    bool away_ = false;

    std::deque<std::wstring> recentLines_;
    std::vector<Clock::time_point> spoken_;
};
