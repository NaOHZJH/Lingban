#pragma once
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>
#include "log.hpp"

// 解码后的帧: 读文件 + stb + 预乘 alpha, 不碰 GL, 可以交给后台线程
struct DecodedImage
{
    int width = 0;
    int height = 0;
    std::uint64_t hash = 0;
    std::vector<unsigned char> pixels; // RGBA, 已预乘 alpha
};

bool decodeImageFile(const std::filesystem::path &path, DecodedImage &image);

class Graphic
{
private:
    GLFWwindow *window = nullptr;
    bool status = true;
    bool glReady = false;
    int width = 0;  // 窗口尺寸(屏幕坐标)
    int height = 0;

    unsigned int program = 0;
    unsigned int vao = 0;
    unsigned int vbo = 0;
    int mixLocation = -1;
    int flipLocation = -1;

    struct Readback;
    std::unique_ptr<Readback> readback;
    void updateLayer();
    bool collect();
    void readDirect();
    void fallback();

    Log &logger;

public:
    Graphic(const char *title, Log &logger);
    ~Graphic();
    void clear();
    // 路径走宽字符, 支持中文素材目录; hash 非空时带回文件内容哈希, 供重复帧去重
    unsigned int loadTexture(const std::filesystem::path &path, std::uint64_t *hash = nullptr);
    unsigned int uploadTexture(const DecodedImage &image); // 主线程: 需要 GL 上下文
    void releaseTexture(unsigned int texture); // 纹理缓存淘汰时归还显存
    void draw(unsigned int texture, unsigned int next = 0, float mix = 0.0f, bool flip = false);
    unsigned int blendTexture(unsigned int a, unsigned int b, float mix); // 预乘 alpha 线性混合, 烘焙中间帧用
    // 每个 tick 都调用，即使纹理未变化也要收取上次提交的最后一帧。
    void present(unsigned int texture, unsigned int next, float mix, bool flip);
    void waitForNextTick(std::chrono::steady_clock::time_point deadline);
    void resize(int logicalWidth, int logicalHeight, double scale); // card.conf 的 [window], 仅启动时应用
    void pollEvents()
    {
        glfwPollEvents();
    }
    bool shouldClose()
    {
        return glfwWindowShouldClose(window);
    }

public:
    GLFWwindow *getWindow() { return window; }
    const GLFWmonitor *getMonitor() { return glfwGetPrimaryMonitor(); }
    int getWidth() const { return width; }
    int getHeight() const { return height; }
    bool getStatus() { return status; }
};
