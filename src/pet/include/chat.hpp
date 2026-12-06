#pragma once

#include "log.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace desktop_pet::client
{
    class BackendClient;
    class ConversationController;
}

enum class SendResult
{
    kSent,         // 已交给通信层
    kNotConnected, // 还没找到后端
    kBusy,         // 上一条还在生成
    kInvalid,      // 本地校验失败, 错误稍后以 kError 事件回来
};

// 后台扫描本机端口找到 AI 服务, 把流式回复交给气泡; 断线后自动重找
class Chat
{
  public:
    struct Event
    {
        enum class Type
        {
            kTextDelta,
            kEmotion,
            kDone,
            kError,
            kDisconnected,
        };
        Type type = Type::kError;
        std::wstring text;
        std::string emotion; // kEmotion 时为协议情绪值（UTF-8）
    };
    using Handler = std::function<void(const Event &)>;

    explicit Chat(Log &logger, std::string session = {});
    ~Chat();
    Chat(const Chat &) = delete;
    Chat &operator=(const Chat &) = delete;

    SendResult send(const std::wstring &text);
    void pump(const Handler &handler); // 主线程每帧调用, 不阻塞
    bool connected() const;

  private:
    void startScan();
    void scanLoop();
    void adopt();
    void dropConnection();

    Log &logger;
    std::atomic<bool> stop{false};
    std::thread scanner;
    std::mutex handoffMutex; // 扫描线程 -> 主线程移交已连接的 client
    std::unique_ptr<desktop_pet::client::BackendClient> pending;
    std::unique_ptr<desktop_pet::client::BackendClient> backend;
    std::unique_ptr<desktop_pet::client::ConversationController> controller;
    std::string sessionId; // 断线重连沿用同一个会话, 后端内存历史还在
};
