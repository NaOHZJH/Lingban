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

// frame_109.png 排在 frame_11.png 之后: 数字段按数值比, 其余按字符比
bool framePathLess(const std::filesystem::path &left, const std::filesystem::path &right);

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
    unsigned int update(double elapsedMs); // 按指定相位取帧: 走路改成距离驱动后用它
    bool reloadConfig();                  // card.conf 变化时重读; false = 有 Error, 保留旧值
    unsigned int nextTexture() const { return sample.b; }
    float mixFactor() const { return sample.mix; }
    double tickMs() const { return config ? config->tickMs() : 20.0; } // 主循环间隔, 热重载后自动生效
    double actionMs(const std::string &action) const; // 一整套动作播完的时长, 缺失返回 0
    std::string emotionAction(const std::string &emotion) const; // card.conf 映射 -> 同名动作 -> idle
    bool getStatus() { return status; }
};
