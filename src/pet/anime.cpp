#include "include/anime.hpp"
#include <algorithm>
#include <filesystem>

namespace
{
    // 待机是慢呼吸/摆动的循环, 100ms/帧看着像抽搐(fish 借 rest 的帧当 idle 时尤其明显)
    int frameDuration(const std::string &action)
    {
        return action == "idle" ? 250 : 100;
    }
}

Anime::Anime(Graphic &graphic, Log &logger, const std::string &directory)
{
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(directory, ec))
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
        std::sort(files.begin(), files.end()); // frame_00 / frame-01 两种命名都能排好

        std::vector<unsigned int> frames;
        for (const auto &file : files)
        {
            unsigned int texture = graphic.loadTexture(file.string().c_str());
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
        logger.error("Anime", "Failed to read " + directory + ": " + ec.message());
        return;
    }
    if (clips.empty())
    {
        logger.error("Anime", "No frames under " + directory);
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

    std::string summary;
    for (const auto &clip : clips)
        summary += " " + clip.first + "=" + std::to_string(clip.second.size());
    logger.info("Anime", directory + summary);
    status = true;
}

void Anime::play(const std::string &action)
{
    auto it = clips.find(action);
    if (it == clips.end() || it->second.empty())
        return; // 未知动作保持当前动作
    if (current == &it->second)
        return;
    current = &it->second;
    frameMs = frameDuration(action);
    clipStart = std::chrono::steady_clock::now();
}

unsigned int Anime::update()
{
    if (current == nullptr)
        return 0;
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - clipStart);
    return (*current)[(size_t)(elapsed.count() / frameMs) % current->size()];
}

