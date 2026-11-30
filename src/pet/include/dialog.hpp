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
    void follow(); // 桌宠移动后把气泡和输入框跟过去
    bool hovered(); // 光标是否停在桌宠、气泡或输入框上
    bool getStatus() { return ready; }
};
