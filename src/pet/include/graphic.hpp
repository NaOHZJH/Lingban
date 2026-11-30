#pragma once
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "log.hpp"

class Graphic
{
private:
    GLFWwindow *window = nullptr;
    bool status = true;
    bool glReady = false;
    int side = 0; // 窗口边长(屏幕坐标), 窗口只包住角色

    unsigned int program = 0;
    unsigned int vao = 0;
    unsigned int vbo = 0;

    Log &logger;

public:
    Graphic(const char *title, Log &logger);
    ~Graphic();
    void clear();
    unsigned int loadTexture(const char *path);
    void draw(unsigned int texture);
    void swapBuffers();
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
    int getSize() { return side; }
    bool getStatus() { return status; }
};