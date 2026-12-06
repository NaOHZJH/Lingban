#include "include/config.hpp"
#include "include/interpolation.hpp"
#include "include/user_paths.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cwctype>
#include <fstream>
#include <random>
#include <system_error>

static_assert(config_ini::kMaxSteps == interpolation::maxSteps,
              "config_ini::kMaxSteps must match interpolation::maxSteps");

namespace
{
const std::wstring FILE_NAME = L"card.conf";

std::string lower(std::string text)
{
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// 同一情绪配了多个动作时随机挑一个: 每次用同一颗引擎, 免得每次引用都重新播种。
std::mt19937& emotionRandomEngine()
{
    static std::mt19937 engine{std::random_device{}()};
    return engine;
}

std::string utf8(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

// 用户覆盖只写需要改的键；不要把角色 card.conf 的默认值抄进来，
// 否则以后更新 card.conf（例如 walk 的 steps）会被旧覆盖永久盖住。
bool writeDefault(const std::filesystem::path& path)
{
    std::ofstream file(path);
    if (file.is_open() == false)
        return false;
    file << "# Lingban Pet 用户覆盖模板\n";
    file << "# 只写需要覆盖的键；未写的键继续沿用 <角色目录>/card.conf。\n";
    file << "# 需要改配置版本时再写 [meta] / version。\n\n";
    file << "# [render]\n# steps = 3\n# bake = false\n# cache_frames = 32\n\n";
    file << "# [window]\n# width = 320\n# height = 320\n# scale = 1.0\n\n";
    file << "# [animations.idle]\n# frame_ms = 250\n\n";
    file << "# [emotions]\n# happy = happy\n# sad = sad\n# curious = think\n";
    return file.good();
}

std::filesystem::path overridePath(const std::filesystem::path& directory,
                                   const std::filesystem::path& dataRoot)
{
    const auto normalized = std::filesystem::weakly_canonical(directory).wstring();
    std::uint64_t hash = 14695981039346656037ull;
    for (wchar_t c : normalized)
    {
        c = static_cast<wchar_t>(towlower(c));
        hash ^= static_cast<std::uint16_t>(c);
        hash *= 1099511628211ull;
    }
    const auto root = dataRoot.empty() ? userDataRoot() : dataRoot;
    return root / L"animations" / std::to_wstring(hash) / FILE_NAME;
}
} // namespace

Config::Config(Log& logger, const std::filesystem::path& directory,
               const std::vector<Action>& actions, const std::filesystem::path& dataRoot)
    : logger(logger), directory(directory), actions(actions)
{
    values = config_ini::makeDefaults(configActions());
    try
    {
        overrideFile = overridePath(directory, dataRoot);
        std::filesystem::create_directories(overrideFile.parent_path());
    }
    catch (...)
    {
        logger.warning("Config", "User animation overrides unavailable; using bundled/default settings");
    }
    load();
    stamps = snapshot();
}

std::vector<config_ini::Action> Config::configActions() const
{
    std::vector<config_ini::Action> result;
    result.reserve(actions.size());
    for (const auto& action : actions)
        result.push_back({action.name, action.keys});
    return result;
}

void Config::ensureOverride()
{
    if (overrideFile.empty())
        return;
    std::error_code ec;
    if (std::filesystem::exists(overrideFile, ec))
        return;
    // 不复制 card.conf：复制会把当时的默认值固化进覆盖，之后 card.conf 更新就再也盖不回来。
    if (writeDefault(overrideFile) == false)
        logger.warning("Config", "Failed to create " + utf8(overrideFile));
}

bool Config::load()
{
    ensureOverride();
    const auto result =
        config_ini::load({directory / FILE_NAME, overrideFile}, configActions());
    diagnostics = result.diagnostics;
    lastError = result.hasError();
    logDiagnostics();
    if (lastError)
        return false;

    values = result.values;
    logger.info("Config", utf8(directory / FILE_NAME) + " version=" + std::to_string(values.version) +
                              " steps=" + std::to_string(values.steps) +
                              " bake=" + std::to_string((int)values.bake));
    return true;
}

void Config::logDiagnostics() const
{
    for (const auto& diagnostic : diagnostics)
    {
        const std::string where = diagnostic.line > 0
            ? utf8(diagnostic.file) + ":" + std::to_string(diagnostic.line)
            : utf8(diagnostic.file);
        if (diagnostic.level == config_ini::Level::Error)
            logger.error("Config", where + " " + diagnostic.message);
        else
            logger.warning("Config", where + " " + diagnostic.message);
    }
}

std::vector<Config::Stamp> Config::snapshot() const
{
    std::vector<Stamp> result;
    for (const auto& path : {directory / FILE_NAME, overrideFile})
    {
        if (path.empty())
            continue;
        Stamp stamp;
        stamp.path = path;
        std::error_code ec;
        stamp.exists = std::filesystem::exists(path, ec);
        if (stamp.exists)
        {
            stamp.time = std::filesystem::last_write_time(path, ec);
            stamp.size = std::filesystem::file_size(path, ec);
        }
        result.push_back(std::move(stamp));
    }
    return result;
}

Config::Poll Config::poll()
{
    auto current = snapshot();
    if (current == stamps)
        return {};

    stamps = std::move(current);
    const bool ok = load();
    stamps = snapshot(); // load 可能创建/复制覆盖文件
    if (ok == false)
        logger.error("Config", "Reload failed; keeping previous configuration");
    return {true, ok};
}

double Config::frameMs(const std::string& action) const
{
    const auto it = values.frameMs.find(action);
    return it == values.frameMs.end() ? 100.0 : it->second;
}

std::string Config::emotionAction(const std::string& emotion) const
{
    const std::string name = lower(emotion);
    if (name == "neutral")
        return {}; // 中性不覆盖普通动作
    const auto mapped = values.emotionAnimation.find(name);
    if (mapped != values.emotionAnimation.end() && mapped->second.empty() == false)
    {
        const auto& candidates = mapped->second;
        if (candidates.size() == 1)
            return candidates.front();
        // 写了好几个候选: 随机挑一个, 同一个情绪每次表现不一样
        std::uniform_int_distribution<std::size_t> pick(0, candidates.size() - 1);
        return candidates[pick(emotionRandomEngine())];
    }
    for (const auto& action : actions)
        if (lower(action.name) == name)
            return action.name;
    for (const auto& action : actions)
        if (lower(action.name) == "idle")
            return action.name;
    return {};
}

double Config::tickMs() const
{
    // 低帧率不拖慢主循环: 鼠标/点击判定都在这个循环里轮询
    return values.fps > 0.0 ? std::min(20.0, 1000.0 / values.fps) : 20.0;
}
