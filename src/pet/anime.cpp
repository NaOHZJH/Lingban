#include "include/anime.hpp"
#include "include/config.hpp"
#include <algorithm>
#include <filesystem>

namespace
{
    // 日志是 UTF-8 文本: 宽路径转 UTF-8, 中文目录名才不会在日志里变乱码
    std::string utf8(const std::filesystem::path &path)
    {
        const auto text = path.u8string();
        return std::string(text.begin(), text.end());
    }
} // namespace

bool framePathLess(const std::filesystem::path &left, const std::filesystem::path &right)
{
    const std::wstring a = left.filename().native();
    const std::wstring b = right.filename().native();
    const auto digit = [](wchar_t c) { return c >= L'0' && c <= L'9'; };
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size())
    {
        if (digit(a[i]) && digit(b[j]))
        {
            std::size_t iEnd = i, jEnd = j;
            while (iEnd < a.size() && digit(a[iEnd]))
                ++iEnd;
            while (jEnd < b.size() && digit(b[jEnd]))
                ++jEnd;
            std::size_t iNum = i, jNum = j;
            while (iNum + 1 < iEnd && a[iNum] == L'0') // 007 与 7 数值相同
                ++iNum;
            while (jNum + 1 < jEnd && b[jNum] == L'0')
                ++jNum;
            const std::size_t iLen = iEnd - iNum, jLen = jEnd - jNum;
            if (iLen != jLen)
                return iLen < jLen; // 位数多的数值大
            if (const int cmp = a.compare(iNum, iLen, b, jNum, jLen); cmp != 0)
                return cmp < 0;
            if (iEnd - i != jEnd - j)
                return iEnd - i < jEnd - j; // 数值相同 (007 / 7): 前导零少的在前
            i = iEnd, j = jEnd;
            continue;
        }
        if (a[i] != b[j])
            return a[i] < b[j];
        ++i, ++j;
    }
    return i == a.size() && j != b.size();
}

Anime::Anime(Graphic &graphic, Log &logger, const std::filesystem::path &directory)
    : logger(logger)
{
    const auto appearance = directory / L"appearance"; // 角色目录下固定一层动画素材
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(appearance, ec))
    {
        if (entry.is_directory() == false)
            continue;

        std::error_code inner;
        std::vector<std::filesystem::path> files;
        for (const auto &file : std::filesystem::directory_iterator(entry.path(), inner))
        {
            if (file.path().extension() == ".png")
                files.push_back(file.path());
        }
        std::sort(files.begin(), files.end(), framePathLess); // frame_00 / frame-01 都按帧号排

        std::vector<unsigned int> frames;
        for (const auto &file : files)
        {
            unsigned int texture = graphic.loadTexture(file);
            if (texture == 0)
            {
                frames.clear(); // 缺帧的动作整段不用, 免得播到一半没贴图
                break;
            }
            frames.push_back(texture);
        }
        if (frames.empty() == false)
            clips[entry.path().filename().string()] = frames;
    }
    if (ec)
    {
        logger.error("Anime", "Failed to read " + utf8(appearance) + ": " + ec.message());
        return;
    }
    if (clips.empty())
    {
        logger.error("Anime", "No frames under " + utf8(appearance));
        return;
    }

    if (clips.count("idle") == 0) // fish 这类素材没有 idle, 借休息/走动的帧当待机
    {
        for (const char *fallback : {"rest", "walk", "drag"})
        {
            if (clips.count(fallback) != 0)
            {
                clips["idle"] = clips[fallback];
                logger.warning("Anime", std::string("No idle frames, using ") + fallback);
                break;
            }
        }
    }

    std::vector<Config::Action> actions;
    for (const auto& [name, frames] : clips)
        actions.push_back({name, frames.size()});
    config = std::make_unique<Config>(logger, directory, actions);
    baked = config->getBake();
    bakeSteps = baked ? config->getSteps() : 0;
    steps = baked ? 0 : config->getSteps();
    if (config->getWidth() > 0 && config->getHeight() > 0)
        graphic.resize(config->getWidth(), config->getHeight(), config->getScale());
    for (auto& [name, frames] : clips)
    {
        durations[name] = config->frameMs(name);
        if (baked && frames.size() > 1)
        {
            durations[name] /= bakeSteps + 1;
            frames = interpolation::bake(graphic, frames, bakeSteps);
        }
    }
    std::string summary;
    for (const auto &clip : clips)
        summary += " " + clip.first + "=" + std::to_string(clip.second.size());
    logger.info("Anime", utf8(directory) + summary);
    status = true;
}

Anime::~Anime() = default;

bool Anime::reloadConfig()
{
    if (config == nullptr)
        return true;

    const int oldWidth = config->getWidth();
    const int oldHeight = config->getHeight();
    const double oldScale = config->getScale();
    const bool oldBake = config->getBake();
    const int oldSteps = config->getSteps();
    const auto result = config->poll();
    if (result.changed == false)
        return true;
    if (result.success == false)
        return false;

    if (oldBake != config->getBake())
        logger.warning("Config", "bake change requires restart; keeping current frames");
    else if (baked && oldSteps != config->getSteps())
        logger.warning("Config", "steps change requires restart when bake is on");
    else if (baked == false)
        steps = config->getSteps();

    if (oldWidth != config->getWidth() || oldHeight != config->getHeight() ||
        oldScale != config->getScale())
        logger.warning("Config", "window change requires restart");

    if (config->getBake() != baked)
        return true; // 烘焙状态变了, 帧和时长都要重启后才能换

    for (auto& [name, frames] : clips)
        durations[name] = baked && frames.size() > 1 ? config->frameMs(name) / (bakeSteps + 1)
                                                      : config->frameMs(name);
    if (auto it = durations.find(currentAction); it != durations.end())
        frameMs = it->second;
    return true;
}

bool Anime::has(const std::string &action) const
{
    return clips.find(action) != clips.end();
}

std::vector<std::string> Anime::actions() const
{
    std::vector<std::string> result;
    result.reserve(clips.size());
    for (const auto &[name, frames] : clips)
        result.push_back(name);
    return result;
}

void Anime::play(const std::string &action)
{
    auto it = clips.find(action);
    if (it == clips.end() || it->second.empty())
        return; // 未知动作保持当前动作
    if (current == &it->second)
        return;
    current = &it->second;
    currentAction = action;
    frameMs = durations.at(action);
    clipStart = std::chrono::steady_clock::now();
}

unsigned int Anime::update()
{
    if (current == nullptr)
        return 0;
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - clipStart);
    return update(static_cast<double>(elapsed.count()));
}

unsigned int Anime::update(double elapsedMs)
{
    if (current == nullptr)
        return 0;
    sample = interpolation::sample(*current, frameMs, elapsedMs, steps);
    return sample.a;
}

double Anime::actionMs(const std::string &action) const
{
    const auto clip = clips.find(action);
    const auto duration = durations.find(action);
    if (clip == clips.end() || duration == durations.end())
        return 0.0;
    return duration->second * static_cast<double>(clip->second.size()); // 烘焙后帧多、单帧短, 总长不变
}

std::string Anime::emotionAction(const std::string &emotion) const
{
    return config ? config->emotionAction(emotion) : std::string{};
}
