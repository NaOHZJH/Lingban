#pragma once

#include "graphic.hpp"
#include "interpolation.hpp"
#include <chrono>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// 一个角色的全部动作: 角色目录下的每个子目录是一段逐帧动画, 子目录名即动作名
class Anime
{
private:
    std::map<std::string, std::vector<unsigned int>> clips;
    const std::vector<unsigned int> *current = nullptr;
    std::map<std::string, double> durations;
    int steps = 0;
    interpolation::Sample sample{};
    double frameMs = 100; // 当前动作每帧时长, 见 anime.cpp 的 frameDuration
    std::chrono::steady_clock::time_point clipStart;
    bool status = false;

public:
    Anime(Graphic &graphic, Log &logger, const std::filesystem::path &directory);
    void play(const std::string &action); // 切换动作, 同一动作不重播
    bool hasAction(const std::string &action) const; // 动作存在且至少一帧
    double actionDurationMs(const std::string &action) const; // 播放一遍的时长, 0 表示无此动作
    unsigned int update();                // 按时间取当前帧贴图, 没有动作时返回 0
    unsigned int nextTexture() const { return sample.b; }
    float mixFactor() const { return sample.mix; }
    bool getStatus() { return status; }
};
