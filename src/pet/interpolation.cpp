#include "include/interpolation.hpp"
#include <cmath>
#include <limits>

int interpolation::clampSteps(int steps)
{
    return steps < 0 ? 0 : steps > maxSteps ? maxSteps : steps;
}

interpolation::Phase
interpolation::phase(double elapsedMs, double frameMs, std::size_t count, int steps)
{
    if (count == 0)
        return {};

    const double pos        = elapsedMs / (frameMs > 0.0 ? frameMs : 100.0);
    if (!(pos >= 0 && pos < static_cast<double>(std::numeric_limits<std::size_t>::max())))
        return {};
    const std::size_t index = static_cast<std::size_t>(pos) % count;
    const int pieces        = clampSteps(steps) + 1;
    if (count < 2 || pieces < 2) // 单帧 / 烘焙后: 逐帧切, 不混合
        return {index, index, 0.0f};

    const double frac = pos - std::floor(pos);
    return {index, (index + 1) % count, (float)(std::round(frac * pieces) / pieces)};
}

interpolation::Sample
interpolation::sample(const std::vector<unsigned int>& frames, double frameMs,
                      double elapsedMs, int steps)
{
    if (frames.empty())
        return {};
    const Phase p = phase(elapsedMs, frameMs, frames.size(), steps);
    if (frames.size() < 2 || clampSteps(steps) < 1)
        return {frames[p.index], 0, 0.0f};
    return {frames[p.index], frames[p.next], p.mix};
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
