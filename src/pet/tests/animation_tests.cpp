#include "include/anime.hpp"
#include "include/config.hpp"
#include "include/config_ini.hpp"
#include "include/interpolation.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <vector>

namespace
{
void write(const std::filesystem::path& path, const std::string& text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path);
    file << text;
}

std::filesystem::path overrideFile(const std::filesystem::path& root)
{
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
        if (entry.path().filename() == L"card.conf")
            return entry.path();
    return {};
}
} // namespace

int main()
{
    using namespace std::filesystem;
    int failures = 0;
    const auto check_impl = [&failures](bool ok, const char* what, int line) {
        if (ok == false)
        {
            ++failures;
            std::cerr << "line " << line << ": check failed: " << what << "\n";
        }
    };
#define check(expr) check_impl((expr), #expr, __LINE__)

    const std::vector<unsigned int> frames{10, 20};
    check(interpolation::phase(-100, 100, 2, 3).index == 0);
    check(interpolation::phase(std::numeric_limits<double>::infinity(), 100, 2, 3).mix == 0);
    check(interpolation::phase(1e30, 100, 2, 3).index < 2);
    auto sample = interpolation::sample(frames, 100, 50, 3);
    check(sample.a == 10 && sample.b == 20 && sample.mix == 0.5f);
    sample = interpolation::sample(frames, 100, 150, 3);
    check(sample.a == 20 && sample.b == 10 && sample.mix == 0.5f);
    sample = interpolation::sample(frames, 100, 200, 0);
    check(sample.a == 10 && sample.b == 0);
    check(interpolation::sample({}, 100, 0, 3).a == 0);

    // phase 只给序号: 流式纹理缓存靠它按需取帧
    const auto p1 = interpolation::phase(50, 100, 2, 3);
    check(p1.index == 0 && p1.next == 1 && p1.mix == 0.5f);
    const auto p2 = interpolation::phase(150, 100, 2, 3);
    check(p2.index == 1 && p2.next == 0 && p2.mix == 0.5f);
    const auto emptyPhase = interpolation::phase(0, 100, 0, 3);
    check(emptyPhase.index == 0 && emptyPhase.next == 0);
    const auto noStep = interpolation::phase(250, 100, 2, 0);
    check(noStep.index == 0 && noStep.next == 0 && noStep.mix == 0.0f);

    // 帧文件自然排序: frame_109 排在 frame_11 之后, 前导零不影响帧号
    std::vector<path> names{path(L"frame_11.png"), path(L"frame_109.png"), path(L"frame_2.png"),
                            path(L"frame_00.png"), path(L"frame_01.png")};
    std::sort(names.begin(), names.end(), framePathLess);
    const std::vector<path> ordered{path(L"frame_00.png"), path(L"frame_01.png"),
                                    path(L"frame_2.png"), path(L"frame_11.png"),
                                    path(L"frame_109.png")};
    check(names == ordered);

    const auto root = temp_directory_path() /
        ("lingban-animation-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    remove_all(root, ec);
    create_directories(root, ec);
    Log logger;

    // 后台解码用的纯函数: 读文件 + stb 解码 + 预乘 alpha, 不碰 GL
    {
        const auto pngDir = root / L"png";
        create_directories(pngDir, ec);
        const unsigned char png1x1[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00,
                                        0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
                                        0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00,
                                        0x00, 0x0D, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0xFC, 0xCF,
                                        0xC0, 0x50, 0x0F, 0x00, 0x04, 0x85, 0x01, 0x80, 0x84, 0xA9, 0x8C,
                                        0x21, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42,
                                        0x60, 0x82};
        {
            std::ofstream file(pngDir / L"one.png", std::ios::binary);
            file.write(reinterpret_cast<const char *>(png1x1), sizeof(png1x1));
        }
        DecodedImage decoded;
        check(decodeImageFile(pngDir / L"one.png", decoded));
        check(decoded.width == 1 && decoded.height == 1 && decoded.pixels.size() == 4 && decoded.hash != 0);
        check(decoded.pixels[0] <= decoded.pixels[3] && decoded.pixels[1] <= decoded.pixels[3] &&
              decoded.pixels[2] <= decoded.pixels[3]); // 预乘后各通道不超过 alpha
        check(!decodeImageFile(pngDir / L"missing.png", decoded) && decoded.pixels.empty());
        write(pngDir / L"empty.png", "");
        check(!decodeImageFile(pngDir / L"empty.png", decoded) && decoded.pixels.empty());
    }

    // INI: 分节、默认合并、每动作覆盖、全局 fps、未知节 Warning
    const auto iniDir = root / L"ini";
    write(iniDir / L"card.conf",
          "[meta]\nversion = 1\n"
          "[render]\nsteps = 3\nbake = false\ncache_frames = 8\n"
          "[window]\nwidth = 320\nheight = 240\nscale = 1.5\n"
          "[animations]\nfps = 20\n"
          "[animations.idle]\nframe_ms = 320\n"
          "[animations.walk]\nfps = 5\n"
          "[unknown]\nx = 1\n");
    Config ini(logger, iniDir, {{"idle", 2}, {"walk", 8}}, root / L"user-ini");
    check(ini.getSteps() == 3 && ini.getBake() == false);
    check(ini.getCacheFrames() == 8);
    check(ini.getWidth() == 320 && ini.getHeight() == 240 && ini.getScale() == 1.5);
    check(ini.frameMs("idle") == 320 && ini.frameMs("walk") == 200);
    check(ini.hasError() == false && ini.getDiagnostics().empty() == false); // unknown section
    check(ini.tickMs() == 20); // fps = 20 被 20ms 上限压住

    // 单个字段非法: 用默认值 + Warning, 不中断
    const auto invalid = root / L"invalid";
    write(invalid / L"card.conf",
          "[render]\nsteps = 99\nbake = maybe\ncache_frames = 9999\n"
          "[window]\nwidth = 100\nheight = 0\nscale = 20\n"
          "[animations.idle]\nframe_ms = 1\nfps = 300\n"
          "[unknown]\nx = 1\n");
    Config invalidConfig(logger, invalid, {{"idle", 2}}, root / L"user-invalid");
    check(invalidConfig.getSteps() == 0 && invalidConfig.getBake() == false);
    check(invalidConfig.getCacheFrames() == 32); // 越界回默认
    check(invalidConfig.getWidth() == 0 && invalidConfig.getHeight() == 0 && invalidConfig.getScale() == 1.0);
    check(invalidConfig.frameMs("idle") == 1500);
    check(invalidConfig.hasError() == false && invalidConfig.getDiagnostics().empty() == false);
    check(invalidConfig.tickMs() == 20); // 没有全局 fps, 用默认

    // 版本过高: Error, 保留默认值
    const auto version = root / L"version";
    write(version / L"card.conf", "[meta]\nversion = 2\n[render]\nsteps = 3\n");
    Config versioned(logger, version, {{"idle", 2}}, root / L"user-version");
    check(versioned.hasError());
    check(versioned.getSteps() == 0 && versioned.frameMs("idle") == 1500);

    // 旧逐行格式: 仍可读, 但给出迁移 Warning
    const auto legacy = root / L"legacy";
    write(legacy / L"card.conf", "@steps 3\n@bake 1\nidle 250\nwalk 120\n");
    Config old(logger, legacy, {{"idle", 2}, {"walk", 8}}, root / L"user-legacy");
    check(old.getSteps() == 3 && old.getBake());
    check(old.frameMs("idle") == 250 && old.frameMs("walk") == 120);
    check(old.hasError() == false && old.getDiagnostics().empty() == false);

    // 没有配置: 默认值, 且不往素材目录写文件
    const auto empty = root / L"read-only-assets";
    create_directories(empty, ec);
    Config defaults(logger, empty, {{"idle", 2}}, root / L"user-empty");
    check(!exists(empty / L"card.conf"));
    check(defaults.frameMs("idle") == 1500);
    check(defaults.getSteps() == interpolation::defaultSteps && defaults.getBake() == false);
    check(exists(root / L"user-empty" / L"animations"));

    // 用户覆盖模板不复制 card.conf 的默认值: 之后 card.conf 更新 steps 仍生效
    const auto templateDir = root / L"template";
    write(templateDir / L"card.conf", "[render]\nsteps = 3\n");
    Config templated(logger, templateDir, {{"idle", 2}}, root / L"user-template");
    check(templated.getSteps() == 3);
    const auto templateOverride = overrideFile(root / L"user-template");
    check(!templateOverride.empty());
    if (!templateOverride.empty())
    {
        std::ifstream file(templateOverride, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(file)), {});
        check(text.find("\nsteps =") == std::string::npos);
        write(templateDir / L"card.conf", "[render]\nsteps = 5\n");
        last_write_time(templateDir / L"card.conf",
                        last_write_time(templateDir / L"card.conf") + std::chrono::seconds(1));
        const auto changed = templated.poll();
        check(changed.changed && changed.success && templated.getSteps() == 5);
    }

    // 主循环间隔: 全局 fps 决定, 上限 20ms; 未配置用 20ms
    check(defaults.tickMs() == 20);
    const auto tickDir = root / L"tick";
    write(tickDir / L"card.conf", "[animations]\nfps = 100\n");
    Config fast(logger, tickDir, {{"idle", 2}}, root / L"user-tick");
    check(fast.tickMs() == 10);

    // 热重载: 改覆盖文件 -> poll 生效; 版本错误保留旧值
    const auto overridePath = overrideFile(root / L"user-ini");
    check(!overridePath.empty());
    if (!overridePath.empty())
    {
        write(overridePath, "[animations.idle]\nframe_ms = 500\n");
        last_write_time(overridePath, last_write_time(overridePath) + std::chrono::seconds(1));
        const auto changed = ini.poll();
        check(changed.changed && changed.success && ini.frameMs("idle") == 500);

        write(overridePath, "[meta]\nversion = 2\n");
        last_write_time(overridePath, last_write_time(overridePath) + std::chrono::seconds(1));
        const auto failed = ini.poll();
        check(failed.changed && failed.success == false);
        check(ini.frameMs("idle") == 500 && ini.hasError());

        write(overridePath, "[animations.idle]\nframe_ms = 600\n");
        last_write_time(overridePath, last_write_time(overridePath) + std::chrono::seconds(1));
        const auto recovered = ini.poll();
        check(recovered.changed && recovered.success && ini.frameMs("idle") == 600);
    }

    // 情绪动作: 映射优先于同名动作, 缺失/非法映射回退, neutral 不覆盖
    const auto emotions = root / L"emotions";
    write(emotions / L"card.conf",
          "[emotions]\n"
          "happy = HAPPY_ANIM\n"
          "sad = missing\n"
          "neutral = rest\n");
    Config emotionConfig(logger, emotions,
                         {{"idle", 2}, {"happy_anim", 2}, {"sad", 2}, {"rest", 2}},
                         root / L"user-emotions");
    check(emotionConfig.emotionAction("neutral").empty());
    check(emotionConfig.emotionAction("happy") == "happy_anim");
    check(emotionConfig.emotionAction("sad") == "sad");     // 非法映射回退同名动作
    check(emotionConfig.emotionAction("curious") == "idle"); // 都没有才回退 idle
    bool unknownSection = false;
    for (const auto& diagnostic : emotionConfig.getDiagnostics())
        if (diagnostic.message.find("unknown section") != std::string::npos)
            unknownSection = true;
    check(emotionConfig.hasError() == false && unknownSection == false);
    check(emotionConfig.getDiagnostics().empty() == false); // 非法映射与 neutral 键仍有 Warning

    // 情绪映射热重载: 覆盖文件新增的映射立即生效, 原有映射保留
    const auto emotionOverride = overrideFile(root / L"user-emotions");
    if (!emotionOverride.empty())
    {
        write(emotionOverride, "[emotions]\ncurious = rest\n");
        last_write_time(emotionOverride, last_write_time(emotionOverride) + std::chrono::seconds(1));
        const auto reloaded = emotionConfig.poll();
        check(reloaded.changed && reloaded.success);
        check(emotionConfig.emotionAction("curious") == "rest");
        check(emotionConfig.emotionAction("happy") == "happy_anim");
    }

    // 数组/区间
    const auto list = config_ini::parseList("1-3, 5, \"a,b\"");
    check(list.size() == 5);
    check(list[0] == "1" && list[1] == "2" && list[2] == "3" && list[3] == "5" && list[4] == "a,b");
    const auto negatives = config_ini::parseList("-3--1");
    check(negatives.size() == 3 && negatives[0] == "-3" && negatives[1] == "-2" && negatives[2] == "-1");

    remove_all(root, ec);
    std::cerr << failures << " animation failures\n";
    return failures ? 1 : 0;
}

