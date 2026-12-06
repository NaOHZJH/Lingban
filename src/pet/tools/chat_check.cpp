// 无窗口自检: 扫端口 -> 发消息 -> 打印流式事件; 只用于开发验证, 仅 Debug 构建生成, 不随应用分发
// 用法: cmake --preset debug 后 cmake --build --preset debug --target desktop_pet_chat_check
//       build\chat_check.exe send 25 3 (先起后端)
#include "include/chat.hpp"
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace
{
    std::string utf8(const std::wstring &text)
    {
        const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
        std::string out((std::size_t)size, '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), size, nullptr, nullptr);
        return out;
    }

    void print(const Chat::Event &event)
    {
        if (event.type == Chat::Event::Type::kEmotion)
        {
            std::printf("emotion: %s\n", event.emotion.c_str());
            std::fflush(stdout);
            return;
        }
        const char *name = event.type == Chat::Event::Type::kTextDelta  ? "delta"
                           : event.type == Chat::Event::Type::kDone     ? "done"
                           : event.type == Chat::Event::Type::kError    ? "error"
                                                                        : "disconnected";
        const std::string text = utf8(event.text);
        std::printf("%s: %s\n", name, text.c_str());
        std::fflush(stdout);
    }
} // namespace

// 参数: [发送] [秒数] [条数]。不连后端时每秒重试发送, 便于验证断线重连
int main(int argc, char **argv)
{
    const bool doSend = argc > 1;
    const int seconds = argc > 2 ? std::atoi(argv[2]) : 25;
    const int messages = argc > 3 ? std::atoi(argv[3]) : 1;
    Log logger;
    Chat chat(logger);
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::seconds(seconds);
    int sent = -1;
    int sentCount = 0;
    bool finished = false;
    bool lastConnected = false;
    auto nextSend = start + std::chrono::seconds(1);
    while (std::chrono::steady_clock::now() < deadline)
    {
        bool doneNow = false;
        chat.pump([&](const Chat::Event &event) {
            print(event);
            if (event.type == Chat::Event::Type::kDone || event.type == Chat::Event::Type::kDisconnected)
                doneNow = true;
        });
        if (chat.connected() != lastConnected)
        {
            lastConnected = chat.connected();
            std::printf("connected=%d\n", (int)lastConnected);
            std::fflush(stdout);
        }
        if (doSend && sent < 0 && std::chrono::steady_clock::now() > nextSend && sentCount < messages)
        {
            sent = (int)chat.send(sentCount == 0 ? L"你好，讲个短故事" : L"再说一句");
            if (sent == 0)
            {
                ++sentCount;
                nextSend = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            }
            else
            {
                sent = -1; // 没连上就每秒再试
                nextSend = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            }
        }
        if (doneNow)
        {
            finished = true;
            if (sentCount >= messages)
                break;
            sent = -1;
            nextSend = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    std::printf("sent=%d connected=%d finished=%d\n", sent, (int)chat.connected(), (int)finished);
    return finished ? 0 : 1;
}

