#pragma once
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <filesystem>
#include "log.hpp"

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

    Log &logger;

public:
    Graphic(const char *title, Log &logger);
    ~Graphic();
    void clear();
    unsigned int loadTexture(const std::filesystem::path &path); // 路径走宽字符, 支持中文素材目录
    void draw(unsigned int texture, unsigned int next = 0, float mix = 0.0f, bool flip = false);
    unsigned int blendTexture(unsigned int a, unsigned int b, float mix); // 预乘 alpha 线性混合, 烘焙中间帧用
    void swapBuffers();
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

// 宿主 (platform) 通过注册消息请求“现在说一句”; 主循环取走后自动清除。
bool takeProactiveNowRequest();