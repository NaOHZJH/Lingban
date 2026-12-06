#include "include/proactive.hpp"

#include <algorithm>
#include <fstream>

#include <nlohmann/json.hpp>

namespace
{
using Clock = std::chrono::steady_clock;

constexpr auto kResponseWindow = std::chrono::seconds(60);   // 说完多久没回应算忽略
constexpr auto kMinGap = std::chrono::seconds(30);           // 两条主动话之间至少隔 30 秒
constexpr auto kInteractionCooldown = std::chrono::minutes(5);
constexpr auto kCapWindow = std::chrono::hours(1);
constexpr auto kDayWindow = std::chrono::hours(24);
constexpr auto kRetryDelay = std::chrono::minutes(5);
constexpr double kAwayThreshold = 30.0 * 60.0; // 系统空闲超过 30 分钟算离开
constexpr double kPresentIdle = 5.0 * 60.0;    // 5 分钟内有过输入才算人在电脑前

int randomBetween(std::mt19937 &rng, int low, int high)
{
    return std::uniform_int_distribution<int>(low, high)(rng);
}

const std::vector<std::wstring> &linesFor(ProactiveReason reason)
{
    static const std::vector<std::wstring> startup = {
        L"我来啦，今天也一起待着吧。",
        L"终于见面了，想聊点什么吗？",
        L"我在这儿，随时可以叫我。",
        L"又是新的一天，先伸个懒腰吧。",
        L"你忙你的，我负责在旁边陪着你。",
    };
    static const std::vector<std::wstring> idle = {
        L"安静了好一会儿，我有点想说话。",
        L"要不要先休息一下眼睛？",
        L"你专注的样子还挺好看的。",
        L"我就在旁边，不打扰你。",
        L"坐久了记得起来走两步。",
        L"有什么想说的，随时告诉我。",
    };
    static const std::vector<std::wstring> returning = {
        L"你回来啦。",
        L"刚刚去哪儿了？我等了好一会儿。",
        L"欢迎回来，先喝口水吧。",
        L"我还以为你把我忘了。",
        L"回来就好，继续陪你。",
    };
    static const std::vector<std::wstring> interact = {
        L"嘿嘿，有点痒。",
        L"别把我拖太远。",
        L"这样摸我会害羞的。",
        L"要我转个圈吗？",
        L"轻一点，我还没站稳。",
        L"放下我啦，我自己能走。",
    };
    static const std::vector<std::wstring> manual = {
        L"在呢，想说什么？",
        L"我听着呢。",
        L"今天过得怎么样？",
        L"叫我来聊天吗？",
        L"嗯，我在。",
    };

    switch (reason)
    {
    case ProactiveReason::kStartup:
        return startup;
    case ProactiveReason::kIdle:
        return idle;
    case ProactiveReason::kReturn:
        return returning;
    case ProactiveReason::kInteract:
        return interact;
    case ProactiveReason::kManual:
        return manual;
    }
    return idle;
}

const char *reasonName(ProactiveReason reason)
{
    switch (reason)
    {
    case ProactiveReason::kStartup:
        return "startup";
    case ProactiveReason::kIdle:
        return "idle";
    case ProactiveReason::kReturn:
        return "return";
    case ProactiveReason::kInteract:
        return "interact";
    case ProactiveReason::kManual:
        return "manual";
    }
    return "unknown";
}
} // namespace

int ProactivePrefs::perHour() const
{
    return level <= 0 ? 1 : (level >= 2 ? 3 : 2);
}

int ProactivePrefs::perDay() const
{
    return level <= 0 ? 3 : (level >= 2 ? 12 : 8);
}

ProactivePrefs loadProactivePrefs(const std::filesystem::path &stateFile)
{
    ProactivePrefs prefs;
    if (stateFile.empty())
        return prefs;

    std::ifstream input(stateFile, std::ios::binary);
    if (input.is_open() == false)
        return prefs;

    nlohmann::json state;
    try
    {
        input >> state;
    }
    catch (const nlohmann::json::exception &)
    {
        return prefs;
    }
    if (state.is_object() == false)
        return prefs;

    const auto table = state.find("proactive");
    if (table == state.end() || table->is_object() == false)
        return prefs;

    const auto enabled = table->find("enabled");
    if (enabled != table->end() && enabled->is_boolean())
        prefs.enabled = enabled->get<bool>();
    const auto level = table->find("level");
    if (level != table->end() && level->is_number_integer())
        prefs.level = std::clamp(level->get<int>(), 0, 2);
    return prefs;
}

Proactive::Proactive(Log &logger, unsigned seed) : logger_(logger), rng_(seed)
{
    resetSchedule(Clock::now());
}

void Proactive::configure(const ProactivePrefs &prefs, Clock::time_point now)
{
    if (prefs.enabled == prefs_.enabled && prefs.level == prefs_.level)
    {
        prefs_ = prefs;
        return;
    }

    const bool wasEnabled = prefs_.enabled;
    prefs_ = prefs;
    if (prefs_.enabled && wasEnabled == false)
        resetSchedule(now);
    if (prefs_.enabled == false)
    {
        manualPending_ = false;
        touchPending_ = false;
        awaitingResponse_ = false;
    }
}

void Proactive::resetSchedule(Clock::time_point now)
{
    startedAt_ = now;
    lastInteraction_ = now;
    nextStartupAt_ = now + std::chrono::seconds(randomBetween(rng_, 30, 60));
    nextIdleAt_ = now + idleInterval();
    nextInteractionAt_ = now + kInteractionCooldown;
    responseDeadline_ = now;
    lastSpoken_ = Clock::time_point{};

    awaitingResponse_ = false;
    ignored_ = 0;
    startupDone_ = false;
    returnPending_ = false;
    touchPending_ = false;
    manualPending_ = false;
    away_ = false;
    recentLines_.clear();
    spoken_.clear();
}

std::chrono::seconds Proactive::idleInterval()
{
    return std::chrono::seconds(randomBetween(rng_, 20 * 60, 40 * 60));
}

int Proactive::backoffMultiplier() const
{
    return 1 << std::min(ignored_, 3); // 1, 2, 4, 8
}

void Proactive::userInteracted(Clock::time_point now)
{
    lastInteraction_ = now;
    if (awaitingResponse_)
    {
        awaitingResponse_ = false;
        ignored_ = 0;
    }
    startupDone_ = true; // 用户已经主动互动, 不再补启动问候
    returnPending_ = false;
    nextIdleAt_ = now + idleInterval();
    nextInteractionAt_ = now + kInteractionCooldown;
}

void Proactive::userTouched(Clock::time_point now)
{
    const bool allowed = now >= nextInteractionAt_;
    userInteracted(now);
    if (allowed)
    {
        touchPending_ = true;
        nextInteractionAt_ = now + kInteractionCooldown;
    }
}

void Proactive::requestManual(Clock::time_point)
{
    manualPending_ = true;
}

std::optional<std::wstring> Proactive::tick(Clock::time_point now, const ProactiveSignals &signals)
{
    if (prefs_.enabled == false)
    {
        manualPending_ = false;
        touchPending_ = false;
        awaitingResponse_ = false;
        return std::nullopt;
    }

    prune(now);
    updateIgnored(now);
    updatePresence(now, signals);

    // 手动触发优先于所有抑制条件 (除了正在生成回复), 方便托盘和演示时验证效果。
    if (manualPending_ && signals.chatBusy == false)
    {
        manualPending_ = false;
        return speak(ProactiveReason::kManual, now);
    }

    if (signals.fullscreen)
    {
        touchPending_ = false;
        return std::nullopt;
    }

    if (signals.dialogOpen || signals.chatBusy)
    {
        // 用户正在对话/输入: 不插话, 空闲计时从这一刻重新开始。
        lastInteraction_ = now;
        startupDone_ = true;
        returnPending_ = false;
        touchPending_ = false;
        nextIdleAt_ = now + idleInterval();
        return std::nullopt;
    }

    if (returnPending_ && canSpeak(now))
    {
        returnPending_ = false;
        return speak(ProactiveReason::kReturn, now);
    }

    if (away_ == false && startupDone_ == false && now >= nextStartupAt_ && canSpeak(now))
    {
        startupDone_ = true;
        return speak(ProactiveReason::kStartup, now);
    }

    if (touchPending_)
    {
        touchPending_ = false;
        if (canSpeak(now))
            return speak(ProactiveReason::kInteract, now);
    }

    if (now >= nextIdleAt_)
    {
        if (away_ == false && signals.systemIdleSeconds < kPresentIdle && canSpeak(now))
            return speak(ProactiveReason::kIdle, now);
        nextIdleAt_ = now + kRetryDelay; // 用户不在或触发额度用完, 过一会儿再看
    }
    return std::nullopt;
}

void Proactive::prune(Clock::time_point now)
{
    spoken_.erase(std::remove_if(spoken_.begin(), spoken_.end(),
                                 [now](Clock::time_point spoken) { return now - spoken >= kDayWindow; }),
                  spoken_.end());
}

void Proactive::updateIgnored(Clock::time_point now)
{
    if (awaitingResponse_ == false || now < responseDeadline_)
        return;

    awaitingResponse_ = false;
    ignored_ = std::min(ignored_ + 1, 4);
    nextIdleAt_ = now + idleInterval() * backoffMultiplier();
    logger_.info("Proactive", "no response; backoff x" + std::to_string(backoffMultiplier()));
}

void Proactive::updatePresence(Clock::time_point now, const ProactiveSignals &signals)
{
    if (signals.systemIdleSeconds >= kAwayThreshold)
    {
        away_ = true;
        return;
    }
    if (away_ && signals.systemIdleSeconds < 5.0)
    {
        away_ = false;
        returnPending_ = true;
        lastInteraction_ = now;
        nextIdleAt_ = now + idleInterval();
    }
}

bool Proactive::canSpeak(Clock::time_point now) const
{
    if (lastSpoken_ != Clock::time_point{} && now - lastSpoken_ < kMinGap)
        return false;

    int lastHour = 0;
    int lastDay = 0;
    for (const Clock::time_point spoken : spoken_)
    {
        if (now - spoken < kCapWindow)
            ++lastHour;
        if (now - spoken < kDayWindow)
            ++lastDay;
    }
    return lastHour < prefs_.perHour() && lastDay < prefs_.perDay();
}

std::wstring Proactive::speak(ProactiveReason reason, Clock::time_point now)
{
    const std::wstring line = pickLine(reason);
    recentLines_.push_back(line);
    while (recentLines_.size() > 3)
        recentLines_.pop_front();

    spoken_.push_back(now);
    lastSpoken_ = now;
    awaitingResponse_ = true;
    responseDeadline_ = now + kResponseWindow;
    nextIdleAt_ = now + idleInterval() * backoffMultiplier();

    logger_.info("Proactive", std::string("spoke reason=") + reasonName(reason) +
                                  " level=" + std::to_string(prefs_.level));
    return line;
}

std::wstring Proactive::pickLine(ProactiveReason reason)
{
    const auto &pool = linesFor(reason);
    if (pool.empty())
        return L"";
    std::vector<std::wstring> candidates;
    for (const auto &line : pool)
        if (std::find(recentLines_.begin(), recentLines_.end(), line) == recentLines_.end())
            candidates.push_back(line);

    if (candidates.empty())
    {
        recentLines_.clear();
        candidates = pool;
    }
    const auto index = std::uniform_int_distribution<std::size_t>(0, candidates.size() - 1)(rng_);
    return candidates[index];
}
