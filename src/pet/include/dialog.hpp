#pragma once
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <functional>
#include <string>
#include "chat.hpp"
#include "log.hpp"

// 双击桌宠唤起的白色对话框: 上面是输出区, 下面是输入区
class Dialog
{
private:
    bool ready = false;

public:
    Dialog(GLFWwindow *petWindow, Log &logger, std::function<SendResult(const std::wstring &)> sender);
    ~Dialog();
    void toggle(); // 显示并聚焦输入框 / 隐藏
    void follow(); // 桌宠移动后把气泡和输入框跟过去
    bool hovered(); // 光标是否停在桌宠、气泡或输入框上
    void replyChunk(const std::wstring &text);   // 流式回复片段, 不加换行
    void replyEnd();                             // 一段回复结束, 补换行
    void appendNotice(const std::wstring &text); // 本地提示行, 比如连接断开
    void say(const std::wstring &text);          // 主动搭话: 气泡显示, 空闲时自动收起
    void tick();                                 // 主循环每帧调用, 处理气泡自动收起
    bool isOpen();                               // 输入框是否显示
    bool getStatus() { return ready; }
};

