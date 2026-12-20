#include "include/chat.hpp"
#include "desktop_pet/client/backend_client.hpp"
#include "desktop_pet/client/controller.hpp"
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <chrono>
#include <utility>
#include <vector>

namespace
{
    const int firstPort = 8000;
    const int lastPort = 8010; // shortcut: 端口范围写死, 后端换到范围外时要改这里
    const std::chrono::milliseconds probeTimeout{2500}; // 关闭端口在这台机器上也要 ~2s 才回绝
    const std::chrono::milliseconds attemptTimeout{900}; // 单个端口的 WebSocket 握手预算
    const std::chrono::milliseconds retryDelay{1500};    // 一轮扫空后歇多久再扫

    // 同时在监听的本机端口: 并发非阻塞连接, 一次 select 等全部结果
    std::vector<int> listeningPorts(std::chrono::milliseconds budget)
    {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
            return {};
        struct Cleanup {
            std::vector<SOCKET> handles;
            ~Cleanup() { for (auto handle : handles) closesocket(handle); WSACleanup(); }
        } cleanup;
        cleanup.handles.reserve(lastPort - firstPort + 1);
        std::vector<SOCKET> sockets;
        std::vector<int> ports;
        fd_set writable;
        FD_ZERO(&writable);
        for (int port = firstPort; port <= lastPort; ++port)
        {
            const SOCKET socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (socketHandle == INVALID_SOCKET)
                continue;
            cleanup.handles.push_back(socketHandle);
            u_long nonBlocking = 1;
            if (ioctlsocket(socketHandle, static_cast<long>(FIONBIO), &nonBlocking) == SOCKET_ERROR)
                continue;
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_port = htons((u_short)port);
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            connect(socketHandle, (const sockaddr *)&address, sizeof(address));
            sockets.push_back(socketHandle);
            ports.push_back(port);
            FD_SET(socketHandle, &writable);
        }

        timeval timeout{};
        timeout.tv_sec = (long)budget.count() / 1000;
        timeout.tv_usec = ((long)budget.count() % 1000) * 1000;
        std::vector<int> open;
        if (select(0, nullptr, &writable, nullptr, &timeout) > 0)
        {
            for (std::size_t i = 0; i < sockets.size(); ++i)
            {
                if (FD_ISSET(sockets[i], &writable) == 0)
                    continue;
                int error = 0;
                int size = sizeof(error);
                if (getsockopt(sockets[i], SOL_SOCKET, SO_ERROR, (char *)&error, &size) == 0 && error == 0)
                    open.push_back(ports[i]);
            }
        }
        return open;
    }

    std::wstring utf16FromUtf8(const std::string &text)
    {
        const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
        if (size <= 0)
            return {};
        std::wstring out((std::size_t)size, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), size);
        return out;
    }

    std::string utf8FromWide(const std::wstring &text)
    {
        const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
        if (size <= 0)
            return {};
        std::string out((std::size_t)size, '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), size, nullptr, nullptr);
        return out;
    }
} // namespace

Chat::Chat(Log &logger, std::string session, std::optional<PersonaCard> persona)
    : logger(logger), sessionId(std::move(session)), persona(std::move(persona))
{
    if (this->persona && this->persona->state == PersonaCard::State::kInvalid)
    {
        logger.error("Chat", "persona invalid: " + this->persona->error);
        setNotice(L"角色卡不可用：" + utf16FromUtf8(this->persona->error) + L"，暂不连接 AI");
        return;
    }
    if (this->persona && this->persona->fromDefault)
        logger.info("Chat", "persona.md not found; using built-in default.md");
    startScan();
}

Chat::~Chat()
{
    stop = true;
    if (scanner.joinable())
        scanner.join(); // 扫描中最多等一次连接预算
    controller.reset(); // transport 回调引用 backend, 必须先毁 controller
    backend.reset();
    pending.reset();
}

SendResult Chat::send(const std::wstring &text)
{
    if (connected() == false)
        return SendResult::kNotConnected;
    if (controller->has_active_request())
        return SendResult::kBusy;
    const std::string utf8 = utf8FromWide(text);
    if (utf8.empty())
        return SendResult::kInvalid;
    const bool sent = controller->SendText(utf8);
    if (sent)
        state_ = State::kWaiting;
    return sent ? SendResult::kSent : SendResult::kInvalid;
}

bool Chat::connected() const
{
    return controller != nullptr && controller->connected();
}

void Chat::pump(const Handler &handler)
{
    adopt();
    if (controller == nullptr || handler == nullptr)
        return;

    desktop_pet::client::BackendEvent backendEvent;
    while (backend->events().TryPop(backendEvent))
        controller->HandleBackendEvent(backendEvent);

    std::wstring text; // 一帧内的片段合成一次插入, 免得每个片段都重画气泡
    const auto flush = [&] {
        if (text.empty() == false)
        {
            handler(Event{Event::Type::kTextDelta, std::move(text), {}});
            text.clear();
        }
    };

    bool lost = false;
    desktop_pet::client::ControllerEvent event;
    while (controller->TryPopEvent(event))
    {
        switch (event.type)
        {
        case desktop_pet::client::ControllerEvent::Type::kTextDelta:
            state_ = State::kSpeaking;
            text += utf16FromUtf8(event.text);
            continue;
        case desktop_pet::client::ControllerEvent::Type::kDone:
            state_ = State::kIdle;
            flush();
            handler(Event{Event::Type::kDone, {}, {},
                          event.done_status == desktop_pet::client::DoneStatus::kCompleted});
            break;
        case desktop_pet::client::ControllerEvent::Type::kError:
            if (event.keeps_active_request)
            {
                logger.warning("Chat", event.error_message);
                break;
            }
            state_ = State::kIdle;
            flush();
            handler(Event{Event::Type::kError, utf16FromUtf8(event.error_message), {}});
            break;
        case desktop_pet::client::ControllerEvent::Type::kDisconnected:
            state_ = State::kIdle;
            lost = true;
            break;
        case desktop_pet::client::ControllerEvent::Type::kConnected:
            break;
        case desktop_pet::client::ControllerEvent::Type::kEmotion:
            // 气泡不展示, 交给动画层; 等 done 后由主循环播放
            handler(Event{Event::Type::kEmotion, {},
                          std::string(desktop_pet::client::to_string(event.emotion))});
            break;
        }
    }
    flush();

    if (lost)
    {
        dropConnection();
        handler(Event{Event::Type::kDisconnected, {}, {}});
        startScan();
    }
}

void Chat::startScan()
{
    if (scanner.joinable())
        scanner.join(); // 找到后端的那次扫描已自行退出, 这里只是收线程
    stop = false;
    // 旧连接的关闭握手可能需要等待，交给扫描线程回收。
    scanner = std::thread([this, previous = std::move(backend)]() mutable {
        previous.reset();
        while (!stop)
        {
            try { scanLoop(); return; }
            catch (const std::exception& error)
            {
                try { logger.error("Chat", error.what()); } catch (...) {}
            }
            catch (...) {}
            for (int i = 0; i < 15 && !stop; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });
}

void Chat::scanLoop()
{
    using namespace desktop_pet::client;
    logger.info("Chat", "Scanning 127.0.0.1:" + std::to_string(firstPort) + "-" + std::to_string(lastPort));
    int deferred = 0;
    while (stop == false)
    {
        for (const int port : listeningPorts(probeTimeout))
        {
            if (stop)
                break;
            BackendOptions options;
            options.port = std::to_string(port);
            options.connect_timeout = attemptTimeout;
            options.handshake_timeout = attemptTimeout;
            auto candidate = std::make_unique<BackendClient>(options);
            candidate->Start();
            BackendEvent event;
            const bool connected =
                candidate->events().WaitPop(event, attemptTimeout) && event.type == BackendEvent::Type::kConnected;
            if (connected == false)
                continue; // 在监听但不是我们的服务, candidate 析构时自己收尾
            if (persona && persona->state == PersonaCard::State::kReady)
            {
                int cleared = 0;
                std::string detail;
                const auto result = applyPersona(port, *persona, cleared, detail);
                if (result == PersonaApplyResult::kApplied)
                {
                    logger.info("Chat", "persona ready id=" + persona->id + " version=" + persona->version +
                        (cleared > 0 ? " sessions_cleared=" + std::to_string(cleared) : ""));
                    deferred = 0;
                }
                else if (result == PersonaApplyResult::kNoControl)
                {
                    setNotice(L"AI 服务不支持人格控制面，暂不连接");
                    logger.error("Chat", "persona control unavailable: " + detail);
                    return;
                }
                else if (result == PersonaApplyResult::kRejected)
                {
                    setNotice(L"角色卡被 AI 服务拒绝：" + utf16FromUtf8(detail) + L"。请修改 persona.md 后重启桌宠");
                    logger.error("Chat", "persona rejected: " + detail);
                    return;
                }
                else
                {
                    logger.warning("Chat", "persona apply deferred: " + detail);
                    if (++deferred >= 10)
                    {
                        setNotice(L"角色卡预置失败：" + utf16FromUtf8(detail) + L"。请检查 AI 服务后重启桌宠");
                        return;
                    }
                    continue;
                }
            }
            {
                std::lock_guard<std::mutex> lock(handoffMutex);
                pending = std::move(candidate);
            }
            logger.info("Chat", "Backend found on port " + std::to_string(port));
            return; // 连接交给主线程, 本次扫描结束
        }
        for (auto waited = std::chrono::milliseconds(0); waited < retryDelay && stop == false;
             waited += std::chrono::milliseconds(100))
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

void Chat::adopt()
{
    std::unique_ptr<desktop_pet::client::BackendClient> found;
    {
        std::lock_guard<std::mutex> lock(handoffMutex);
        found = std::move(pending);
    }
    if (found == nullptr)
        return;

    backend = std::move(found);
    desktop_pet::client::BackendClient *raw = backend.get();
    desktop_pet::client::ControllerTransport transport;
    transport.send = [raw](std::string frame) { raw->Send(std::move(frame)); };
    transport.close = [raw] { raw->Close(); };
    desktop_pet::client::ControllerOptions options;
    options.session_id = sessionId;
    controller = std::make_unique<desktop_pet::client::ConversationController>(std::move(transport), options);
    // 扫描线程已消费连接事件。必须先恢复连接状态，再读取可能已排队的断线事件。
    desktop_pet::client::BackendEvent connectedEvent;
    connectedEvent.type = desktop_pet::client::BackendEvent::Type::kConnected;
    controller->HandleBackendEvent(connectedEvent);
    sessionId = controller->session_id(); // 首连生成, 重连沿用
}

void Chat::dropConnection()
{
    state_ = State::kIdle;
    controller.reset();
}

void Chat::setNotice(std::wstring text)
{
    std::lock_guard<std::mutex> lock(noticeMutex);
    notice = std::move(text);
}

bool Chat::takeNotice(std::wstring &out)
{
    std::lock_guard<std::mutex> lock(noticeMutex);
    if (notice.empty())
        return false;
    out = std::move(notice);
    notice.clear();
    return true;
}
