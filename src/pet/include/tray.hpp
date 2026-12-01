#pragma once
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "log.hpp"

// 任务栏托盘图标: 右键弹出菜单, 目前只有"退出"
class Tray
{
private:
    bool ready = false;

public:
    Tray(GLFWwindow *petWindow, Log &logger);
    ~Tray();
    bool getStatus() { return ready; }
};
