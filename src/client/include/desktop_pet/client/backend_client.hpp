#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

#include "desktop_pet/client/event_queue.hpp"

namespace desktop_pet::client {

struct BackendOptions {
  std::string host = "127.0.0.1";
  std::string port;
  std::string target = "/ws";
  std::chrono::milliseconds connect_timeout{5000};
  std::chrono::milliseconds handshake_timeout{5000};
  std::chrono::milliseconds close_timeout{2000};
  std::size_t event_queue_capacity = 1024;
  // Bounds cover queued-but-not-yet-sent Send() frames as well as the frame
  // currently being written. 0 disables that bound. Exceeding either limit is a
  // disconnect, never a silently dropped frame.
  std::size_t max_pending_sends = 64;
  std::size_t max_pending_send_bytes = 1024 * 1024;
};

struct BackendEvent {
  enum class Type {
    kConnected,
    kText,
    kDisconnected,
  };

  enum class DisconnectReason {
    kNone,
    kConnectFailed,
    kHandshakeFailed,
    kReadFailed,
    kWriteFailed,
    kTimeout,
    kRemoteClose,
    kLocalClose,
    kProtocolError,
    kEventQueueOverflow,
    kSendQueueOverflow,
    kInternalError,
  };

  Type type = Type::kDisconnected;
  std::uint64_t generation = 0;
  std::string text;  // raw server text frame for kText
  DisconnectReason reason = DisconnectReason::kNone;
  std::string detail;
};

// Asynchronous WebSocket client built on WinHTTP: the Windows WebSocket API
// performs the HTTP upgrade and the frame layer. A command thread owns connect,
// sends and close; a receive thread blocks in WinHttpWebSocketReceive. Send()
// and Close() are the only thread-safe entry points and never block the caller.
// Events are delivered through the bounded queue returned by events(). There is
// no reconnect, retry, or automatic replay.
class BackendClient {
 public:
  explicit BackendClient(BackendOptions options);
  ~BackendClient();

  BackendClient(const BackendClient&) = delete;
  BackendClient& operator=(const BackendClient&) = delete;

  // May be called once. Connecting starts asynchronously.
  void Start();

  // Posts a complete text frame. Frames submitted while disconnected, closing
  // or stopped are dropped; the resulting disconnect event ends waiters.
  // Exceeding max_pending_sends/max_pending_send_bytes disconnects explicitly.
  void Send(std::string text_frame);

  // Posts a graceful close. Idempotent; destruction performs a bounded close.
  void Close();

  EventQueue<BackendEvent>& events() { return *events_; }
  const EventQueue<BackendEvent>& events() const { return *events_; }

 private:
  struct State;

  BackendOptions options_;
  // Shared so a detached network thread can safely outlive this object.
  std::shared_ptr<EventQueue<BackendEvent>> events_;
  std::shared_ptr<State> state_;
  std::thread thread_;
};

}  // namespace desktop_pet::client
