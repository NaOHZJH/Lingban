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
    std::wstring speakerName = L"桌宠";
    std::wstring windowTitle = L"灵伴";

public:
    Dialog(GLFWwindow *petWindow, Log &logger, std::function<SendResult(const std::wstring &)> sender,
           std::wstring speakerName = L"桌宠", std::wstring windowTitle = L"灵伴");
    ~Dialog();
    void toggle(); // 显示并聚焦输入框 / 隐藏
    void follow(); // 桌宠移动后把气泡和输入框跟过去
    bool hovered(); // 光标是否停在桌宠、气泡或输入框上
    void replyChunk(const std::wstring &text);   // 流式回复片段, 不加换行
    void replyEnd();                             // 一段回复结束, 补换行
    void appendNotice(const std::wstring &text); // 本地提示行, 比如连接断开
    bool getStatus() { return ready; }
};

