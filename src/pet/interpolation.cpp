#include "include/interpolation.hpp"
#include <cmath>

int interpolation::clampSteps(int steps)
{
    return steps < 0 ? 0 : steps > maxSteps ? maxSteps : steps;
}

interpolation::Sample
interpolation::sample(const std::vector<unsigned int>& frames, double frameMs,
                      double elapsedMs, int steps)
{
    if (frames.empty())
        return {};

    const double pos        = elapsedMs / (frameMs > 0.0 ? frameMs : 100.0);
    const std::size_t index = (std::size_t)pos % frames.size();
    const int pieces =
        clampSteps(steps) + 1;           // 每段切成的份数, 也是 mix 的量化粒度
    if (frames.size() < 2 || pieces < 2) // 单帧 / 烘焙后: 逐帧切, 不混合
        return {frames[index], 0, 0.0f};

    const double frac = pos - std::floor(pos);
    return {frames[index],
            frames[(index + 1) % frames.size()], // 循环首尾也过渡
            (float)(std::round(frac * pieces) / pieces)};
}

std::vector<unsigned int>
interpolation::bake(Graphic& graphic,
                    const std::vector<unsigned int>& keyframes, int steps)
{
    const int pieces = clampSteps(steps) + 1;
    if (keyframes.size() < 2 || pieces < 2)
        return keyframes;

    std::vector<unsigned int> frames;
    frames.reserve(keyframes.size() * (std::size_t)pieces);
    for (std::size_t i = 0; i < keyframes.size(); ++i)
    {
        frames.push_back(keyframes[i]);
        const unsigned int next = keyframes[(i + 1) % keyframes.size()];
        for (int step = 1; step < pieces; ++step)
            frames.push_back(graphic.blendTexture(keyframes[i], next,
                                                  (float)step / (float)pieces));
    }
    return frames;
}