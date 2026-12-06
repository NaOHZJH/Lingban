#pragma once

#include "graphic.hpp"
#include <cstddef>
#include <vector>

// 关键帧之间的过渡: 播放时混合相邻两帧(零显存),
// 或启动时烘焙成中间帧纹理(省重绘, 费显存); 后者目前没有调用方(bake 已被流式缓存取代), 保留给预生成场景
namespace interpolation
{
struct Sample
{
    unsigned int a = 0;    // 当前帧贴图
    unsigned int b = 0;    // 下一帧贴图, 0 表示不用混合
    float mix      = 0.0f; // b 的权重 0..1, 已量化
};

// 只要帧序号时用它: 流式纹理缓存按序号取贴图, 不必先有一整段纹理
struct Phase
{
    std::size_t index = 0; // 当前帧序号
    std::size_t next  = 0; // 下一帧序号
    float mix         = 0.0f;
};

constexpr int defaultSteps = 0; // 默认不插: 交叉淡化遇到帧间位移就是重影, 需要时在 card.conf 里开
constexpr int maxSteps     = 8; // 配错时的上限, 免得显存被 9 倍撑爆

int clampSteps(int steps);

// 按时间取帧序号与混比; count = 0 返回全 0, steps = 0 或单帧不再混合
Phase phase(double elapsedMs, double frameMs, std::size_t count, int steps);

// 按时间取样; steps = 0 退化为逐帧播放(烘焙后用这种); 单帧素材返回该帧
Sample sample(const std::vector<unsigned int>& frames, double frameMs,
              double elapsedMs, int steps);

// 展开成每段 (steps+1) 张的纹理序列, 循环首尾也插; 未开或不足 2 帧时原样返回
std::vector<unsigned int>
bake(Graphic& graphic, const std::vector<unsigned int>& keyframes, int steps);
} // namespace interpolation