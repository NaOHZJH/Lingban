#pragma once

#include "graphic.hpp"
#include <chrono>
#include <map>
#include <string>
#include <vector>

// 一个角色的全部动作: 角色目录下的每个子目录是一段逐帧动画, 子目录名即动作名
class Anime
{
private:
    std::map<std::string, std::vector<unsigned int>> clips;
    const std::vector<unsigned int> *current = nullptr;
    std::chrono::steady_clock::time_point clipStart;
    bool status = false;

public:
    Anime(Graphic &graphic, Log &logger, const std::string &directory);
    void play(const std::string &action); // 切换动作, 同一动作不重播
    unsigned int update();                // 按时间取当前帧贴图, 没有动作时返回 0
    bool getStatus() { return status; }
};
