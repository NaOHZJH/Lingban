#pragma once
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "log.hpp"

// 双击桌宠唤起的白色对话框: 上面是输出区, 下面是输入区
class Dialog
{
private:
    bool ready = false;

public:
    Dialog(GLFWwindow *petWindow, Log &logger);
    ~Dialog();
    void toggle(); // 显示并聚焦输入框 / 隐藏
    bool getStatus() { return ready; }
};
