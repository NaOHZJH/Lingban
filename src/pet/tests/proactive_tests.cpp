// 主动搭话调度器的无窗口测试: 用注入的时钟和信号覆盖触发、抑制和频率上限。
#include "include/proactive.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

namespace
{
using Clock = Proactive::Clock;

ProactiveSignals present()
{
    ProactiveSignals signals;
    signals.dialogOpen = false;
    signals.chatBusy = false;
    signals.fullscreen = false;
    signals.systemIdleSeconds = 0.0;
    return signals;
}

int failures = 0;

void check(bool ok, const char *name)
{
    if (ok == false)
    {
        std::cerr << "FAIL: " << name << "\n";
        ++failures;
    }
}
} // namespace

int main()
{
    Log logger;
    const ProactivePrefs defaults;

    // 关闭时不说话
    {
        Proactive proactive(logger, 1);
        proactive.configure(ProactivePrefs{false, 1}, Clock::now());
        const auto start = Clock::now();
        bool spoke = false;
        for (int second = 0; second <= 7200; second += 10)
            spoke = spoke || proactive.tick(start + std::chrono::seconds(second), present()).has_value();
        check(spoke == false, "disabled stays silent");
    }

    // 启动问候: 30-60s 后触发一次
    {
        Proactive proactive(logger, 2);
        const auto start = Clock::now();
        proactive.configure(defaults, start);
        const auto line = proactive.tick(start + std::chrono::minutes(2), present());
        check(line.has_value() && line->empty() == false, "startup greeting");
        check(proactive.tick(start + std::chrono::minutes(3), present()).has_value() == false,
              "startup greeting only once");
    }

    // 对话框打开或正在生成回复时不插话
    {
        Proactive proactive(logger, 3);
        const auto start = Clock::now();
        proactive.configure(defaults, start);
        auto signals = present();
        signals.dialogOpen = true;
        check(proactive.tick(start + std::chrono::minutes(2), signals).has_value() == false, "dialog suppresses");
        signals.dialogOpen = false;
        signals.chatBusy = true;
        check(proactive.tick(start + std::chrono::minutes(2), signals).has_value() == false, "chat suppresses");
    }

    // 全屏应用时不说话
    {
        Proactive proactive(logger, 4);
        const auto start = Clock::now();
        proactive.configure(defaults, start);
        proactive.userInteracted(start); // 跳过启动问候
        auto signals = present();
        signals.fullscreen = true;
        check(proactive.tick(start + std::chrono::minutes(45), signals).has_value() == false, "fullscreen suppresses");
        signals.fullscreen = false;
        check(proactive.tick(start + std::chrono::minutes(45) + std::chrono::seconds(1), signals).has_value(),
              "idle resumes after fullscreen");
    }

    // 用户离开(系统空闲)不说, 回来时问候一次
    {
        Proactive proactive(logger, 5);
        const auto start = Clock::now();
        proactive.configure(defaults, start);
        proactive.userInteracted(start);
        auto away = present();
        away.systemIdleSeconds = 2000.0;
        check(proactive.tick(start + std::chrono::minutes(45), away).has_value() == false, "away stays silent");
        auto back = present();
        back.systemIdleSeconds = 0.0;
        check(proactive.tick(start + std::chrono::minutes(46), back).has_value(), "return greeting");
    }

    // 没有回应时退避: 第一条之后至少 40 分钟内不再说
    {
        Proactive proactive(logger, 8);
        const auto start = Clock::now();
        proactive.configure(defaults, start);
        proactive.userInteracted(start);
        check(proactive.tick(start + std::chrono::minutes(45), present()).has_value(), "idle line for backoff test");
        bool spoke = false;
        for (int second = 1; second <= 35 * 60; second += 5)
            spoke = spoke || proactive.tick(start + std::chrono::minutes(45) + std::chrono::seconds(second),
                                            present()).has_value();
        check(spoke == false, "ignored line backs off");
    }

    // 频率上限: 任意滚动 1 小时内 <=2 条
    {
        Proactive proactive(logger, 6);
        const auto start = Clock::now();
        proactive.configure(defaults, start);
        proactive.userInteracted(start);
        std::vector<Clock::time_point> lines;
        for (int second = 0; second <= 3 * 3600; ++second)
        {
            const auto now = start + std::chrono::seconds(second);
            if (proactive.tick(now, present()).has_value())
            {
                lines.push_back(now);
                proactive.userInteracted(now); // 模拟用户回应, 清掉忽略计数
            }
        }
        bool withinCap = true;
        for (std::size_t i = 0; i < lines.size(); ++i)
        {
            int inHour = 0;
            for (std::size_t j = 0; j < lines.size(); ++j)
                if (lines[j] >= lines[i] && lines[j] - lines[i] < std::chrono::hours(1))
                    ++inHour;
            if (inHour > 2)
                withinCap = false;
        }
        check(withinCap, "at most two per rolling hour");
        check(lines.size() <= 6, "at most six over three hours");
    }

    // 托盘手动触发优先, 且关闭时不生效
    {
        Proactive proactive(logger, 7);
        const auto start = Clock::now();
        proactive.configure(defaults, start);
        proactive.requestManual(start);
        check(proactive.tick(start + std::chrono::seconds(1), present()).has_value(), "manual speaks");
        proactive.requestManual(start + std::chrono::seconds(2));
        check(proactive.tick(start + std::chrono::seconds(3), present()).has_value(), "manual bypasses min gap");
    }

    // platform.json 读取: 缺省、有效、越界
    {
        const auto file = std::filesystem::temp_directory_path() / L"lingban-proactive-prefs.json";
        std::error_code ec;
        std::filesystem::remove(file, ec);
        const auto missing = loadProactivePrefs(file);
        check(missing.enabled && missing.level == 1, "missing prefs use defaults");

        {
            std::ofstream out(file, std::ios::binary);
            out << R"({"proactive":{"enabled":false,"level":9}})";
        }
        const auto loaded = loadProactivePrefs(file);
        check(loaded.enabled == false, "prefs read enabled");
        check(loaded.level == 2, "prefs clamp level");

        {
            std::ofstream out(file, std::ios::binary);
            out << R"({"proactive":{"enabled":"yes","level":1}})";
        }
        check(loadProactivePrefs(file).enabled, "wrong type falls back");
        std::filesystem::remove(file, ec);
    }

    std::cerr << failures << " proactive failures\n";
    return failures == 0 ? 0 : 1;
}
