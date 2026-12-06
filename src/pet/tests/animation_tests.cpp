#include "include/interpolation.hpp"
#include "include/config.hpp"
#include <cmath>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
int main() {
    int failures = 0;
    auto check = [&](bool ok) { if (!ok) ++failures; };
    const std::vector<unsigned int> frames{10, 20};
    auto s = interpolation::sample(frames, 100, 50, 3);
    check(s.a == 10 && s.b == 20 && s.mix == 0.5f);
    s = interpolation::sample(frames, 100, 150, 3);
    check(s.a == 20 && s.b == 10 && s.mix == 0.5f);
    s = interpolation::sample(frames, 100, 200, 0);
    check(s.a == 10 && s.b == 0);
    check(interpolation::sample({}, 100, 0, 3).a == 0);
    const auto dir = std::filesystem::temp_directory_path() /
        ("lingban-animation-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(dir);
    { std::ofstream f(dir / "card.conf"); f << "idle 320\n@steps 1e100\n@bake 1\n"; }
    { std::ofstream f(dir / "animation.conf"); f << "idle 999\n"; } // 旧文件名不再读取
    Log logger;
    Config config(logger, dir, {{"idle", 2}}, dir / "user");
    check(config.frameMs("idle") == 320 && config.getSteps() == interpolation::maxSteps && config.getBake());
    const auto empty = dir / "read-only-assets"; // 没有配置: 默认不插帧, 且不往素材目录写文件
    std::filesystem::create_directory(empty);
    Config defaults(logger, empty, {{"idle", 2}}, dir / "user");
    check(!std::filesystem::exists(empty / "card.conf"));
    check(defaults.frameMs("idle") == 1500);
    check(defaults.getSteps() == interpolation::defaultSteps && defaults.getBake() == false);
    check(std::filesystem::exists(dir / "user" / "animations"));
    std::filesystem::remove_all(dir);
    std::cerr << failures << " animation failures\n";
    return failures ? 1 : 0;
}
