#pragma once

#include "log.hpp"
#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// 素材 animation.conf 为只读默认值；可写覆盖保存到用户数据目录。
class Config
{
  private:
    std::map<std::string, double> durations; // 每个动作的每帧毫秒

    int steps = 0; // 实时插值每段中间画数, 与 interpolation::defaultSteps 一致
    bool bake = false; // 启动时是否烘焙成中间帧纹理

  public:
    struct Action
    {
        std::string name;
        std::size_t keys = 0; // 关键帧数, 算默认帧时长用
    };

    Config(Log& logger, const std::filesystem::path& directory,
           const std::vector<Action>& actions,
           const std::filesystem::path& dataRoot = {});

    double frameMs(const std::string& action) const; // 构造期已算好
    int getSteps() const { return steps; }
    bool getBake() const { return bake; }
};