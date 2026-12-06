#pragma once
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <functional>
#include <string>
#include "chat.hpp"
#include "log.hpp"

// 桌宠交互: 输入框 + 输出气泡(只留最后一次回复) + 历史大气泡; 双击桌宠唤出输入框
class Dialog
{
private:
    bool ready = false;

public:
    Dialog(GLFWwindow *petWindow, Log &logger, std::wstring petName,
           std::function<SendResult(const std::wstring &)> sender);
    ~Dialog();
    void toggle();         // 显示并聚焦输入框 / 隐藏
    void follow();         // 桌宠移动后把气泡和输入框跟过去
    bool hovered();        // 光标是否停在桌宠、气泡或输入框上
    bool visible() const;  // 输入窗是否可见（对话是否打开）
    void showContextMenu();                      // 右键菜单: 历史对话 / 逐个气泡开关
    void showHistory();                          // 显示历史大气泡并刷新内容
    void replyChunk(const std::wstring &text);   // 流式回复片段, 不加换行
    void replyEnd();                             // 一段回复结束, 补换行
    bool getStatus() { return ready; }
};
