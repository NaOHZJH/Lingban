#pragma once

#include "config.hpp"
#include "graphic.hpp"
#include "interpolation.hpp"
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

// 一个角色的全部动作: 角色目录下的每个子目录是一段逐帧动画, 子目录名即动作名
class Anime
{
private:
    std::map<std::string, std::vector<unsigned int>> clips;
    const std::vector<unsigned int> *current = nullptr;
    std::map<std::string, double> durations;
    std::unique_ptr<Config> config;
    Log &logger;
    std::string currentAction;
    int steps = 0;
    bool baked = false;
    int bakeSteps = 0;
    interpolation::Sample sample{};
    double frameMs = 100; // 当前动作每帧时长, 见 anime.cpp 的 frameDuration
    std::chrono::steady_clock::time_point clipStart;
    bool status = false;

public:
    Anime(Graphic &graphic, Log &logger, const std::filesystem::path &directory);
    ~Anime();
    void play(const std::string &action); // 切换动作, 同一动作不重播
    bool has(const std::string &action) const;
    std::vector<std::string> actions() const;
    unsigned int update();                // 按时间取当前帧贴图, 没有动作时返回 0
    bool reloadConfig();                  // card.conf 变化时重读; false = 有 Error, 保留旧值
    unsigned int nextTexture() const { return sample.b; }
    float mixFactor() const { return sample.mix; }
    bool getStatus() { return status; }
};
