#include "include/behavior.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace
{
void write(const std::filesystem::path& path, const std::string& text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << text;
}

void bump(const std::filesystem::path& path)
{
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(path, ec);
    if (!ec)
        std::filesystem::last_write_time(path, time + std::chrono::seconds(1),
                                         ec);
}

BehaviorContext context()
{
    return {};
}
} // namespace

int main()
{
    using namespace std::filesystem;
    int failures     = 0;
    const auto check = [&failures](bool ok, const char* label)
    {
        if (!ok)
        {
            ++failures;
            std::cerr << "FAIL " << label << "\n";
        }
    };

    const auto root =
        temp_directory_path() /
        ("lingban-behavior-test-" +
         std::to_string(
             std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    remove_all(root, ec);
    create_directories(root, ec);

    Log logger;
    const std::vector<std::string> actions{"idle", "walk", "rest", "drag",
                                           "think"};

    // 缺失 behavior.conf: 不启用，主循环走 legacy
    const auto missingDir = root / L"missing";
    create_directories(missingDir, ec);
    Behavior missing(logger, missingDir, actions);
    check(missing.active() == false, "missing inactive");

    const auto dir = root / L"basic";
    write(
        dir / L"behavior.conf",
        "[meta]\nversion = 1\n\n"
        "[rule.drag]\npriority = 10\ndragging = true\nanimation = drag\n\n"
        "[rule.chat]\npriority = 20\nchat_waiting = true\nanimation = think\n\n"
        "[rule.dialog]\npriority = 30\ndialog_visible = true\nanimation = "
        "idle\n\n"
        "[rule.hover]\npriority = 40\ndialog_hovered = true\nanimation = "
        "rest\n\n"
        "[rule.wander]\npriority = 50\nidle_ms = 3000\nwander = true\n\n"
        "[rule.idle]\npriority = 100\nanimation = idle\n");
    Behavior behavior(logger, dir, actions);
    check(behavior.active(), "basic active");

    auto ctx = context();
    check(behavior.tick(ctx).animation == "idle" &&
              behavior.tick(ctx).wander == false,
          "idle fallback");
    ctx.dragging = true;
    check(behavior.tick(ctx).animation == "drag" &&
              behavior.tick(ctx).wander == false,
          "drag priority");
    ctx           = context();
    ctx.chatState = Chat::State::kWaiting;
    check(behavior.tick(ctx).animation == "think", "chat waiting think");
    ctx.dragging = true;
    check(behavior.tick(ctx).animation == "drag", "drag wins over chat");
    ctx               = context();
    ctx.dialogVisible = true;
    check(behavior.tick(ctx).animation == "idle", "dialog idle");
    ctx               = context();
    ctx.dialogHovered = true;
    check(behavior.tick(ctx).animation == "rest", "hover rest");
    ctx      = context();
    ctx.idle = std::chrono::milliseconds(2999);
    check(behavior.tick(ctx).wander == false, "idle below threshold");
    ctx.idle          = std::chrono::milliseconds(3000);
    const auto wander = behavior.tick(ctx);
    check(wander.animation.empty() && wander.wander, "idle wander threshold");

    // false 取反
    const auto negatedDir = root / L"negated";
    write(negatedDir / L"behavior.conf",
          "[meta]\nversion = 1\n"
          "[rule.not_waiting]\npriority = 5\nchat_waiting = false\nanimation = "
          "idle\n"
          "[rule.waiting]\npriority = 10\nchat_waiting = true\nanimation = "
          "think\n");
    Behavior negated(logger, negatedDir, actions);
    ctx = context();
    check(negated.tick(ctx).animation == "idle", "false condition matches");
    ctx.chatState = Chat::State::kWaiting;
    check(negated.tick(ctx).animation == "think", "false condition skips");

    // has_animation 缺失时走回退规则
    const auto noThinkDir = root / L"no-think";
    write(
        noThinkDir / L"behavior.conf",
        "[meta]\nversion = 1\n"
        "[rule.think]\npriority = 10\nchat_waiting = true\nhas_animation = "
        "think\nanimation = think\n"
        "[rule.wait]\npriority = 20\nchat_waiting = true\nanimation = idle\n");
    Behavior noThink(logger, noThinkDir, {"idle", "walk", "rest", "drag"});
    check(noThink.active() && noThink.hasError() == false,
          "has_animation warning is not error");
    ctx           = context();
    ctx.chatState = Chat::State::kWaiting;
    check(noThink.tick(ctx).animation == "idle", "has_animation fallback");

    // 未知动画回退 idle
    const auto unknownDir = root / L"unknown-animation";
    write(unknownDir / L"behavior.conf",
          "[meta]\nversion = 1\n"
          "[rule.idle]\npriority = 100\nanimation = missing\n");
    Behavior unknown(logger, unknownDir, actions);
    check(unknown.active() == true, "unknown animation still active");
    check(unknown.tick(context()).animation == "idle",
          "unknown animation falls back");

    // 非法配置 -> inactive + error
    const auto invalidCases = std::vector<std::pair<std::string, std::string>>{
        {"version", "[meta]\nversion = 2\n[rule.a]\nanimation = idle\n"},
        {"unknown key", "[rule.a]\nwat = true\nanimation = idle\n"},
        {"unknown section", "[oops]\nx = 1\n"},
        {"no action", "[rule.a]\npriority = 1\n"},
        {"empty", ""},
        {"bad idle", "[rule.a]\nidle_ms = nope\nanimation = idle\n"},
    };
    for (const auto& [label, text] : invalidCases)
    {
        const auto invalidDir = root / ("invalid-" + label);
        write(invalidDir / L"behavior.conf", text);
        Behavior invalid(logger, invalidDir, actions);
        check(invalid.active() == false && invalid.hasError(), label.c_str());
    }

    // 热重载: 增删改；失败时保留上一份
    const auto reloadDir = root / L"reload";
    Behavior reload(logger, reloadDir, actions);
    check(reload.active() == false, "reload starts inactive");
    write(
        reloadDir / L"behavior.conf",
        "[meta]\nversion = 1\n[rule.idle]\npriority = 100\nanimation = idle\n");
    bump(reloadDir / L"behavior.conf");
    check(reload.poll() && reload.active(), "reload activates");

    write(reloadDir / L"behavior.conf", "[meta]\nversion = 2\n");
    bump(reloadDir / L"behavior.conf");
    check(reload.poll() && reload.hasError(), "reload invalid keeps previous");
    check(reload.active() && reload.tick(context()).animation == "idle",
          "previous rules still active");

    remove(reloadDir / L"behavior.conf", ec);
    check(reload.poll() && reload.active() == false,
          "reload deletion disables");

    write(
        reloadDir / L"behavior.conf",
        "[meta]\nversion = 1\n[rule.idle]\npriority = 100\nanimation = rest\n");
    bump(reloadDir / L"behavior.conf");
    check(reload.poll() && reload.active(), "reload re-adds");
    check(reload.tick(context()).animation == "rest", "reload uses new rule");

    // BOM 与注释
    const auto bomDir = root / L"bom";
    write(bomDir / L"behavior.conf",
          "\xEF\xBB\xBF# comment\n[meta]\nversion = 1 # "
          "inline\n[rule.idle]\nanimation = idle ; inline\n");
    Behavior bom(logger, bomDir, actions);
    check(bom.active(), "BOM and comments");

    remove_all(root, ec);
    if (failures != 0)
    {
        std::cerr << failures << " behavior checks failed\n";
        return 1;
    }
    std::cout << "behavior checks passed\n";
    return 0;
}
