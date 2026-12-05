#include "include/config.hpp"
#include "include/user_paths.hpp"
#include <cstdint>
#include "include/interpolation.hpp"
#include <cmath>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace
{
const char* FILE_NAME   = "animation.conf";
const double minFrameMs = 10.0;   // 手改失误护栏: 小于 10ms 看不出动作
const double maxFrameMs = 2000.0; // 大于 2s 像卡死

// 没有配置时的默认节奏, 与引入配置前的行为逐帧一致: idle 3s 一循环, 其余
// 100ms/帧
double defaultFrameMs(const std::string& action, std::size_t keys)
{
    return action == "idle" && keys > 0 ? 3000.0 / (double)keys : 100.0;
}

// 首次运行补一份可直接改的默认配置
void writeDefault(Log& logger, const std::filesystem::path& path,
                  const std::vector<Config::Action>& actions,
                  const std::map<std::string, double>& durations)
{
    std::ofstream file(path);
    if (file.is_open() == false)
    {
        logger.warning("Config", "Failed to create " + path.string());
        return;
    }
    file << "# Lingban Pet 生成的默认配置: 每行「动作名 每帧毫秒」, "
            "未列出的动作走默认\n";
    file << "# 默认: idle = 3000ms / 帧数, 其余 100ms/帧\n";
    file << "@steps " << interpolation::defaultSteps
         << "    # 每段关键帧之间插的中间画数(0 关闭); 交叉淡化会让帧间位移大的动作重影\n";
    file << "@bake 0     # 0=播放时混合相邻帧(零显存) 1=启动时烘焙成纹理(显存 "
            "x (steps+1))\n";
    for (const auto& action : actions)
    {
        auto it = durations.find(action.name);
        if (it != durations.end())
            file << action.name << " " << (long)std::lround(it->second) << "\n";
    }
    logger.info("Config", "Generated default " + path.string());
}

void read(Log& logger, const std::filesystem::path& path, int& steps,
          bool& bake, std::map<std::string, double>& durations)
{
    std::ifstream file(path);
    if (file.is_open() == false)
        return;

    std::string line;
    int lineNo = 0;
    while (std::getline(file, line))
    {
        ++lineNo;
        const std::string raw = line;
        const auto hash       = line.find('#'); // 行尾注释
        if (hash != std::string::npos)
            line.erase(hash);

        std::istringstream stream(line);
        std::string key;
        stream >> key;
        if (stream.fail())
            continue;

        double value = 0;
        stream >> value;
        if (stream.fail() || !std::isfinite(value))
        {
            logger.warning("Config", path.filename().string() + ":" +
                                         std::to_string(lineNo) +
                                         " ignored: " + raw);
            continue;
        }

        if (key == "@steps")
        {
            steps = interpolation::clampSteps(static_cast<int>(std::lround(std::clamp(value, 0.0, static_cast<double>(interpolation::maxSteps)))));
        }
        else if (key == "@bake")
        {
            bake = value >= 0.5 || value <= -0.5;
        }
        else if (value < minFrameMs || value > maxFrameMs)
        {
            logger.warning("Config", path.filename().string() + ":" +
                                         std::to_string(lineNo) +
                                         " ignored: " + raw);
        }
        else
        {
            durations[key] = std::lround(value);
        }
    }
    logger.info("Config", path.string() + " steps=" + std::to_string(steps) +
                              " bake=" + std::to_string((int)bake));
}
} // namespace

Config::Config(Log& logger, const std::filesystem::path& directory,
               const std::vector<Action>& actions, const std::filesystem::path& dataRoot)
    : steps(interpolation::defaultSteps)
{
    for (const auto& action : actions) // 先算默认, 配置文件只需覆盖想改的动作
        durations[action.name] = defaultFrameMs(action.name, action.keys);

    // Bundled settings are read-only defaults. Per-asset overrides live in user data.
    read(logger, directory / FILE_NAME, steps, bake, durations);
    try {
        const auto normalized = std::filesystem::weakly_canonical(directory).wstring();
        std::uint64_t hash = 14695981039346656037ull;
        for (wchar_t c : normalized) {
            c = static_cast<wchar_t>(towlower(c));
            hash ^= static_cast<std::uint16_t>(c);
            hash *= 1099511628211ull;
        }
        const auto folder = (dataRoot.empty() ? userDataRoot() : dataRoot) / L"animations" / std::to_wstring(hash);
        std::filesystem::create_directories(folder);
        const auto path = folder / FILE_NAME;
        if (!std::filesystem::exists(path)) {
            if (std::filesystem::exists(directory / FILE_NAME))
                std::filesystem::copy_file(directory / FILE_NAME, path);
            else writeDefault(logger, path, actions, durations);
        }
        read(logger, path, steps, bake, durations);
    } catch (...) {
        logger.warning("Config", "User animation overrides unavailable; using bundled/default settings");
    }
}

double Config::frameMs(const std::string& action) const
{
    auto it = durations.find(action);
    return it == durations.end() ? 100.0 : it->second;
}