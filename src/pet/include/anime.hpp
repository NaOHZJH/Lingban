#pragma once

#include "config.hpp"
#include "graphic.hpp"
#include "interpolation.hpp"
#include "texture_cache.hpp"
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

// frame_109.png 排在 frame_11.png 之后: 数字段按数值比, 其余按字符比
bool framePathLess(const std::filesystem::path &left, const std::filesystem::path &right);

// 一个角色的全部动作: 角色目录下的每个子目录是一段逐帧动画, 子目录名即动作名
class Anime
{
private:
    // 构造时只记帧文件; 贴图按帧进有界缓存, 显存不随动作数/帧数增长
    struct Frame
    {
        std::filesystem::path file;
        std::uint64_t hash = 0; // 0 = 还没解码过(或文件读不到)
        bool failed = false;    // 解码失败过, 不再重试
    };
    struct Clip
    {
        std::vector<Frame> frames;
    };
    struct DecodedFrame
    {
        Frame *frame = nullptr;
        DecodedImage image;
        bool ok = false;
    };

    std::map<std::string, Clip> clips;
    Clip *current = nullptr;
    std::map<std::string, double> durations;
    TextureCache textures;
    std::size_t textureCapacity = 32; // [render] cache_frames; 显存上限 = 容量 x 单帧

    // 后台解码: 主线程只做上传和 GL 绘制, 缺帧不再卡 tick
    std::thread loader;
    std::mutex loaderMutex;
    std::condition_variable loaderWake;
    std::deque<Frame *> loaderQueue;
    std::unordered_set<Frame *> loaderPending;
    std::deque<DecodedFrame> loaderReady;
    bool loaderStop = false;

    std::unique_ptr<Config> config;
    Graphic &graphic;
    Log &logger;
    std::string currentAction;
    int steps = 0;
    interpolation::Sample sample{};
    double frameMs = 100; // 当前动作每帧时长, 见 anime.cpp 的 frameDuration
    std::chrono::steady_clock::time_point clipStart;
    bool status = false;

    unsigned int textureAt(const Frame &frame);
    void requestTexture(Frame &frame);
    void prefetchFrom(Clip &clip, std::size_t index, std::size_t ready = 0);
    void drainDecoded();
    void applyDecoded(DecodedFrame &decoded);
    void evictTextures();
    void stopLoader();
    void loaderLoop();

public:
    Anime(Graphic &graphic, Log &logger, const std::filesystem::path &directory);
    ~Anime();
    void play(const std::string &action); // 切换动作, 同一动作不重播
    bool has(const std::string &action) const;
    std::vector<std::string> actions() const;
    unsigned int update();                 // 按时间取当前帧贴图, 没有动作时返回 0
    unsigned int update(double elapsedMs); // 按指定相位取帧: 走路改成距离驱动后用它
    bool reloadConfig();                   // card.conf 变化时重读; false = 有 Error, 保留旧值
    unsigned int nextTexture() const { return sample.b; }
    float mixFactor() const { return sample.mix; }
    double tickMs() const { return config ? config->tickMs() : 20.0; } // 主循环间隔, 热重载后自动生效
    double actionMs(const std::string &action) const; // 一整套动作播完的时长, 缺失返回 0
    std::string emotionAction(const std::string &emotion) const; // card.conf 映射 -> 同名动作 -> idle
    bool getStatus() { return status; }
};
