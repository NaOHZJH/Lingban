#include "desktop_pet/client/backend_client.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/connect.hpp>
#include <boost/asio/error.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/system/error_code.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "desktop_pet/client/protocol.hpp"

namespace desktop_pet::client {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace websocket = beast::websocket;
using boost::system::error_code;

namespace {

std::string HostHeader(const BackendOptions& options) {
  std::string host = options.host;
  if (host.find(':') != std::string::npos &&
      (host.empty() || host.front() != '[')) {
    host = "[" + host + "]";
  }
  return host + ":" + options.port;
}

}  // namespace

// All completion handlers capture weak_from_this(): the io_context is owned by
// State, so strong captures would form a shutdown cycle for pending handlers.
struct BackendClient::State : std::enable_shared_from_this<BackendClient::State> {
  enum class TimerStage {
    kNone,
    kConnect,
    kHandshake,
    kClose,
  };

  State(BackendOptions options_in,
        std::shared_ptr<EventQueue<BackendEvent>> event_queue)
      : options(std::move(options_in)),
        events(std::move(event_queue)),
        work(asio::make_work_guard(io)),
        resolver(io),
        ws(io),
        timer(io) {}

  void BeginConnect() {
    if (stopped.load() || closing) {
      return;
    }
    ++generation;
    const std::uint64_t gen = generation;
    connected = false;
    closing = false;
    close_started = false;
    disconnected_reported = false;
    read_in_progress = false;
    write_in_progress = false;
    handshake_done = false;
    write_queue.clear();

    ArmTimer(options.connect_timeout, TimerStage::kConnect, gen);
    resolver.async_resolve(
        options.host, options.port,
        [weak = weak_from_this(), gen](
            error_code ec, asio::ip::tcp::resolver::results_type results) {
          auto self = weak.lock();
          if (!self || self->generation != gen || self->stopped.load() ||
              self->closing) {
            return;
          }
          if (ec) {
            self->Fail(BackendEvent::DisconnectReason::kConnectFailed, ec.message(), gen);
            return;
          }
          self->OnResolved(std::move(results), gen);
        });
  }

  void OnResolved(asio::ip::tcp::resolver::results_type results, std::uint64_t gen) {
    if (generation != gen || stopped.load() || closing) {
      return;
    }
    beast::get_lowest_layer(ws).async_connect(
        std::move(results),
        [weak = weak_from_this(), gen](error_code ec,
                                       const asio::ip::tcp::endpoint&) {
          auto self = weak.lock();
          if (!self || self->generation != gen || self->stopped.load() ||
              self->closing) {
            return;
          }
          if (ec) {
            self->Fail(BackendEvent::DisconnectReason::kConnectFailed, ec.message(), gen);
            return;
          }
          self->ArmTimer(self->options.handshake_timeout, TimerStage::kHandshake, gen);
          self->ws.async_handshake(
              HostHeader(self->options), self->options.target,
              [weak, gen](error_code handshake_ec) {
                auto self = weak.lock();
                if (!self || self->generation != gen || self->stopped.load() ||
                    self->closing) {
                  return;
                }
                if (handshake_ec) {
                  self->Fail(BackendEvent::DisconnectReason::kHandshakeFailed,
                             handshake_ec.message(), gen);
                  return;
                }
                self->CancelTimer();
                self->ws.text(true);
                self->ws.read_message_max(kMaxFrameBytes);
                self->handshake_done = true;
                self->connected = true;
                self->EmitConnected();
                self->DoRead();
                self->DoWrite();
              });
        });
  }

  void DoRead() {
    if (stopped.load() || closing || !connected || read_in_progress) {
      return;
    }
    read_in_progress = true;
    const std::uint64_t gen = generation;
    ws.async_read(
        read_buffer,
        [weak = weak_from_this(), gen](error_code ec, std::size_t bytes) {
          auto self = weak.lock();
          if (!self) {
            return;
          }
          self->read_in_progress = false;
          if (self->generation != gen || self->stopped.load()) {
            return;
          }
          if (self->closing) {
            self->MaybeStartCloseHandshake();
            return;
          }
          if (ec) {
            if (ec == websocket::error::closed) {
              self->RequestClose(BackendEvent::DisconnectReason::kRemoteClose,
                                 "server closed the WebSocket",
                                 websocket::close_code::normal);
            } else if (ec == websocket::error::message_too_big) {
              self->ProtocolClose(websocket::close_code::too_big,
                                  "frame exceeds 64 KiB");
            } else {
              self->Finish(BackendEvent::DisconnectReason::kReadFailed, ec.message());
            }
            return;
          }
          if (!self->ws.got_text()) {
            self->ProtocolClose(websocket::close_code::unknown_data,
                                "only text frames are supported");
            return;
          }
          if (bytes > kMaxFrameBytes) {
            self->ProtocolClose(websocket::close_code::too_big,
                                "frame exceeds 64 KiB");
            return;
          }

          std::string text = beast::buffers_to_string(self->read_buffer.data());
          self->read_buffer.consume(self->read_buffer.size());
          self->EmitText(std::move(text));
          if (!self->stopped.load() && !self->closing) {
            self->DoRead();
          }
        });
  }

  void DoWrite() {
    if (stopped.load() || closing || !connected || write_in_progress ||
        write_queue.empty()) {
      return;
    }
    write_in_progress = true;
    // Popping now leaves the shared buffer owned solely by the completion
    // handler, so clearing the queue for a close never drops a live buffer.
    auto frame = std::move(write_queue.front());
    write_queue.pop_front();
    const std::uint64_t gen = generation;
    ws.async_write(
        asio::buffer(*frame),
        [weak = weak_from_this(), gen, frame](error_code ec, std::size_t) {
          auto self = weak.lock();
          if (!self) {
            return;
          }
          self->ReleaseSend(frame->size());
          self->write_in_progress = false;
          if (self->generation != gen || self->stopped.load()) {
            return;
          }
          if (self->closing) {
            self->MaybeStartCloseHandshake();
            return;
          }
          if (ec) {
            self->Finish(BackendEvent::DisconnectReason::kWriteFailed, ec.message());
            return;
          }
          self->DoWrite();
        });
  }

  void EnqueueWrite(std::string frame) {
    if (stopped.load() || closing || !connected) {
      ReleaseSend(frame.size());
      return;
    }
    write_queue.push_back(std::make_shared<std::string>(std::move(frame)));
    DoWrite();
  }

  // Reserves one sent frame against the bounded send budget. Called on the
  // caller thread so posted-but-not-yet-run sends are counted too.
  bool TryReserveSend(std::size_t bytes) {
    const std::size_t count = pending_sends.fetch_add(1) + 1;
    const std::size_t total = pending_send_bytes.fetch_add(bytes) + bytes;
    const bool ok =
        (options.max_pending_sends == 0 || count <= options.max_pending_sends) &&
        (options.max_pending_send_bytes == 0 ||
         total <= options.max_pending_send_bytes);
    if (!ok) {
      pending_sends.fetch_sub(1);
      pending_send_bytes.fetch_sub(bytes);
    }
    return ok;
  }

  void ReleaseSend(std::size_t bytes) {
    pending_sends.fetch_sub(1);
    pending_send_bytes.fetch_sub(bytes);
  }

  void RequestClose(BackendEvent::DisconnectReason reason, std::string detail,
                    websocket::close_code code) {
    if (stopped.load() || closing) {
      return;
    }
    closing = true;
    connected = false;
    close_reason = reason;
    close_detail = std::move(detail);
    close_code = code;
    CancelTimer();
    // The close deadline starts here, even if a slow write delays the
    // handshake. Pending frames are never replayed; only waiting frames are
    // released here, while the in-flight buffer is owned by its handler.
    ArmTimer(options.close_timeout, TimerStage::kClose, generation);
    for (const auto& frame : write_queue) {
      ReleaseSend(frame->size());
    }
    write_queue.clear();

    if (!ws.is_open() || !handshake_done) {
      Finish(close_reason, close_detail);
      return;
    }
    // Never cancel the pending read: let it finish (or race with the close
    // handshake) so a slow peer cannot turn a graceful close into an abort.
    MaybeStartCloseHandshake();
  }

  void MaybeStartCloseHandshake() {
    if (stopped.load() || close_started || !handshake_done || write_in_progress) {
      return;
    }
    close_started = true;
    if (!ws.is_open()) {
      Finish(close_reason, close_detail);
      return;
    }

    const std::uint64_t gen = generation;
    ws.async_close(
        websocket::close_reason(close_code),
        [weak = weak_from_this(), gen](error_code ec) {
          auto self = weak.lock();
          if (!self || self->generation != gen || self->stopped.load()) {
            return;
          }
          self->CancelTimer();
          if (ec) {
            self->Finish(self->close_reason,
                         self->close_detail + ": " + ec.message());
          } else {
            self->Finish(self->close_reason, self->close_detail);
          }
        });
  }

  void ProtocolClose(websocket::close_code code, std::string detail) {
    RequestClose(BackendEvent::DisconnectReason::kProtocolError, std::move(detail), code);
  }

  void ArmTimer(std::chrono::milliseconds duration, TimerStage stage,
                std::uint64_t gen) {
    timer_stage = stage;
    timer.expires_after(duration);
    timer.async_wait([weak = weak_from_this(), gen, stage](error_code ec) {
      auto self = weak.lock();
      if (!self || ec == asio::error::operation_aborted) {
        return;
      }
      if (self->generation != gen || self->stopped.load() ||
          self->timer_stage != stage) {
        return;
      }
      if (stage == TimerStage::kClose) {
        self->Finish(BackendEvent::DisconnectReason::kTimeout, "close timeout");
      } else if (stage == TimerStage::kConnect) {
        self->Finish(BackendEvent::DisconnectReason::kTimeout, "connect timeout");
      } else {
        self->Finish(BackendEvent::DisconnectReason::kTimeout,
                     "handshake timeout");
      }
    });
  }

  void CancelTimer() {
    timer_stage = TimerStage::kNone;
    error_code ignore;
    timer.cancel(ignore);
  }

  void EmitConnected() {
    BackendEvent event;
    event.type = BackendEvent::Type::kConnected;
    event.generation = generation;
    events->Push(std::move(event), true);
  }

  // A raw-frame backlog is converted into a disconnect instead of silently
  // losing a done/error frame, so waiters still receive a terminal event.
  void EmitText(std::string text) {
    BackendEvent event;
    event.type = BackendEvent::Type::kText;
    event.generation = generation;
    event.text = std::move(text);
    const std::size_t before = events->dropped();
    events->Push(std::move(event), false);
    if (!stopped.load() && events->dropped() != before) {
      Finish(BackendEvent::DisconnectReason::kEventQueueOverflow,
             "consumer event queue overflow");
    }
  }

  void ReportDisconnected(BackendEvent::DisconnectReason reason,
                          std::string detail) {
    if (disconnected_reported) {
      return;
    }
    disconnected_reported = true;
    BackendEvent event;
    event.type = BackendEvent::Type::kDisconnected;
    event.generation = generation;
    event.reason = reason;
    event.detail = std::move(detail);
    events->Push(std::move(event), true);
  }

  // Locking closes the predicate-check/wait race with the destructor.
  void NotifyStopped() {
    {
      std::lock_guard<std::mutex> lock(wait_mutex);
    }
    wait_cv.notify_all();
  }

  void Finish(BackendEvent::DisconnectReason reason, std::string detail) {
    if (stopped.exchange(true)) {
      return;
    }
    CancelTimer();
    connected = false;
    closing = true;
    error_code ignore;
    beast::get_lowest_layer(ws).socket().close(ignore);
    ReportDisconnected(reason, std::move(detail));
    NotifyStopped();
    io.stop();
  }

  void Fail(BackendEvent::DisconnectReason reason, std::string detail,
            std::uint64_t gen) {
    if (generation != gen) {
      return;
    }
    Finish(reason, std::move(detail));
  }

  BackendOptions options;
  std::shared_ptr<EventQueue<BackendEvent>> events;
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> work;
  asio::ip::tcp::resolver resolver;
  websocket::stream<beast::tcp_stream> ws;
  asio::steady_timer timer;
  beast::flat_buffer read_buffer;
  std::deque<std::shared_ptr<const std::string>> write_queue;
  std::atomic<std::size_t> pending_sends{0};
  std::atomic<std::size_t> pending_send_bytes{0};
  std::atomic<bool> overflow_reported{false};

  BackendEvent::DisconnectReason close_reason =
      BackendEvent::DisconnectReason::kLocalClose;
  std::string close_detail;
  websocket::close_code close_code = websocket::close_code::normal;

  std::uint64_t generation = 0;
  TimerStage timer_stage = TimerStage::kNone;
  bool connected = false;
  bool closing = false;
  bool close_started = false;
  bool handshake_done = false;
  bool read_in_progress = false;
  bool write_in_progress = false;
  bool disconnected_reported = false;
  std::atomic<bool> stopped{false};

  std::mutex wait_mutex;
  std::condition_variable wait_cv;
};

BackendClient::BackendClient(BackendOptions options)
    : options_(std::move(options)),
      events_(std::make_shared<EventQueue<BackendEvent>>(
          options_.event_queue_capacity)) {}

BackendClient::~BackendClient() {
  auto state = state_;
  if (!state) {
    return;
  }

  if (thread_.joinable() && thread_.get_id() == std::this_thread::get_id()) {
    // Destruction from a network callback cannot join itself.
    state->stopped.store(true);
    state->io.stop();
    thread_.detach();
    state_.reset();
    return;
  }

  if (thread_.joinable()) {
    std::weak_ptr<State> weak = state;
    asio::post(state->io, [weak] {
      if (auto live = weak.lock()) {
        live->RequestClose(BackendEvent::DisconnectReason::kLocalClose,
                           "client destroyed", websocket::close_code::normal);
      }
    });
    {
      std::unique_lock<std::mutex> lock(state->wait_mutex);
      state->wait_cv.wait_for(
          lock, state->options.close_timeout + std::chrono::milliseconds(500),
          [&state] { return state->stopped.load(); });
    }
    state->io.stop();
    thread_.join();
  }
  state_.reset();
}

void BackendClient::Start() {
  if (state_) {
    return;
  }
  auto state = std::make_shared<State>(options_, events_);
  try {
    // The work guard keeps run() alive until BeginConnect is posted.
    thread_ = std::thread([state] {
      try {
        state->io.run();
      } catch (...) {
        // A thrown network callback must still end waiters with a disconnect,
        // not just flip an internal flag they cannot observe.
        state->Finish(BackendEvent::DisconnectReason::kInternalError,
                      "network thread exception");
      }
    });
  } catch (...) {
    state->io.stop();
    throw;
  }

  state_ = state;
  try {
    std::weak_ptr<State> weak = state;
    asio::post(state->io, [weak] {
      if (auto live = weak.lock()) {
        live->BeginConnect();
      }
    });
  } catch (...) {
    state->stopped.store(true);
    state->io.stop();
    thread_.join();
    state_.reset();
    throw;
  }
}

void BackendClient::Send(std::string text_frame) {
  auto state = state_;
  if (!state || state->stopped.load()) {
    return;
  }
  const std::size_t bytes = text_frame.size();
  if (!state->TryReserveSend(bytes)) {
    if (!state->overflow_reported.exchange(true)) {
      std::weak_ptr<State> weak = state;
      asio::post(state->io, [weak] {
        if (auto live = weak.lock()) {
          live->Finish(BackendEvent::DisconnectReason::kSendQueueOverflow,
                       "send queue exceeds its count or byte limit");
        }
      });
    }
    return;
  }
  std::weak_ptr<State> weak = state;
  asio::post(state->io, [weak, frame = std::move(text_frame)]() mutable {
    if (auto live = weak.lock()) {
      live->EnqueueWrite(std::move(frame));
    }
  });
}

void BackendClient::Close() {
  auto state = state_;
  if (!state || state->stopped.load()) {
    return;
  }
  std::weak_ptr<State> weak = state;
  asio::post(state->io, [weak] {
    if (auto live = weak.lock()) {
      live->RequestClose(BackendEvent::DisconnectReason::kLocalClose,
                         "local close", websocket::close_code::normal);
    }
  });
}

}  // namespace desktop_pet::client
