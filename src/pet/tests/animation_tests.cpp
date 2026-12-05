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
    { std::ofstream f(dir / "animation.conf"); f << "idle 320\n@steps 1e100\n@bake 1\n"; }
    Log logger;
    Config config(logger, dir, {{"idle", 2}});
    check(config.frameMs("idle") == 320 && config.getSteps() == interpolation::maxSteps && config.getBake());
    const auto fresh = dir / "fresh"; // 没有配置: 生成的默认必须不插帧, 免得逐帧素材一上来就重影
    std::filesystem::create_directory(fresh);
    Config defaults(logger, fresh, {{"idle", 2}});
    check(defaults.getSteps() == interpolation::defaultSteps && defaults.getBake() == false);
    std::filesystem::remove_all(dir);
    std::cerr << failures << " animation failures\n";
    return failures ? 1 : 0;
}
