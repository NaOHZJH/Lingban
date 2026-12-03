#pragma once

#include "log.hpp"
#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// 每个素材目录的 animation.conf: 缺失时按默认规则生成一份, 已有的绝不覆盖
class Config
{
  private:
    std::map<std::string, double> durations; // 每个动作的每帧毫秒

    int steps = 3; // 实时插值每段中间画数, 与 interpolation::defaultSteps 一致
    bool bake = false; // 启动时是否烘焙成中间帧纹理

  public:
    struct Action
    {
        std::string name;
        std::size_t keys = 0; // 关键帧数, 算默认帧时长用
    };

    Config(Log& logger, const std::filesystem::path& directory,
           const std::vector<Action>& actions);

    double frameMs(const std::string& action) const; // 构造期已算好
    int getSteps() const { return steps; }
    bool getBake() const { return bake; }
};