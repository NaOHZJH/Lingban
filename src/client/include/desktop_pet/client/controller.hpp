#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>

#include "desktop_pet/client/backend_client.hpp"
#include "desktop_pet/client/event_queue.hpp"
#include "desktop_pet/client/protocol.hpp"

namespace desktop_pet::client {

// Main-thread callbacks supplied by the host. send() must be thread-safe or
// post to the network thread (BackendClient::Send does); close() likewise.
struct ControllerTransport {
  std::function<void(std::string)> send;
  std::function<void()> close;
};

struct ControllerOptions {
  std::string session_id;  // empty generates an anonymous session id
  std::size_t max_pending_deltas = 256;
  std::size_t event_queue_capacity = 1024;
};

struct ControllerEvent {
  enum class Type {
    kConnected,
    kDisconnected,
    kTextDelta,
    kEmotion,
    kDone,
    kError,
  };

  Type type = Type::kError;
  std::optional<std::string> session_id;
  std::optional<std::string> request_id;
  std::int64_t seq = 0;
  std::string text;
  Emotion emotion = Emotion::kNeutral;
  DoneStatus done_status = DoneStatus::kCompleted;
  ErrorCode error_code = ErrorCode::kInvalidMessage;
  std::string error_message;
  bool retryable = false;
  ErrorScope error_scope = ErrorScope::kMessage;
  bool keeps_active_request = false;  // kError: the original request continues.
  BackendEvent::DisconnectReason disconnect_reason =
      BackendEvent::DisconnectReason::kNone;
  std::string disconnect_detail;
};

// Main-thread protocol/session state machine. It consumes BackendEvents,
// builds client frames, sequences text_delta fragments, filters cancelled
// requests and emits application events. It never performs network I/O.
// There is no reconnect or replay; after a fatal queue fault or disconnect the
// owner must build a new BackendClient and controller.
class ConversationController {
 public:
  explicit ConversationController(ControllerTransport transport,
                                  ControllerOptions options = {});
  ~ConversationController() = default;

  ConversationController(const ConversationController&) = delete;
  ConversationController& operator=(const ConversationController&) = delete;

  // Starts a request when connected and idle. Returns false if busy,
  // disconnected, or the text fails local protocol validation (an error event
  // is emitted for the latter).
  bool SendText(std::string_view text);

  // Requests cancellation of the single in-flight request. Idempotent.
  bool CancelActive();

  // Feed one network event on the main thread.
  void HandleBackendEvent(const BackendEvent& event);

  bool TryPopEvent(ControllerEvent& out) { return events_.TryPop(out); }

  bool connected() const noexcept { return connected_; }
  bool has_active_request() const noexcept { return phase_ != Phase::kIdle; }
  const std::string& session_id() const noexcept { return session_id_; }
  const std::string& active_request_id() const noexcept {
    return active_request_id_;
  }
  std::size_t buffered_fragments() const noexcept { return pending_.size(); }
  std::size_t dropped_events() const { return events_.dropped(); }

 private:
  enum class Phase {
    kIdle,
    kWaiting,
    kCancelling,
  };

  void HandleDisconnect(const BackendEvent& event);
  void HandleRawText(std::string_view raw);
  void HandleServerMessage(const ServerMessage& message);
  void HandleError(const ServerMessage& message);
  void BufferDelta(std::int64_t seq, const std::string& text);
  void AdvancePast(std::int64_t seq);
  void DrainPending();
  void EmitDelta(std::int64_t seq, const std::string& text);
  void Emit(ControllerEvent event, bool critical);
  void EmitLocalError(ErrorCode code, std::string message);
  void LocalProtocolFault(ErrorCode code, std::string message);
  void EnterFault(std::string detail);
  bool MatchesActive(const ServerMessage& message) const noexcept;
  void ClearActive();
  std::string MakeId(std::string_view prefix);

  ControllerTransport transport_;
  ControllerOptions options_;
  EventQueue<ControllerEvent> events_;
  std::string session_id_;
  std::mt19937_64 rng_;

  Phase phase_ = Phase::kIdle;
  bool connected_ = false;
  bool cancel_sent_ = false;
  // Set when this controller has delivered a queue-overflow fault. There is no
  // reconnect support: the owner must create a new BackendClient and controller.
  bool faulted_ = false;
  // int64 cannot represent the successor of its maximum seq; stop expecting
  // more ordered fragments in that degenerate case instead of overflowing.
  bool seq_exhausted_ = false;
  // After a rejected cancel the filtered cancel window may leave a seq hole;
  // the next fragment re-anchors ordering instead of faulting the live request.
  bool resync_seq_ = false;
  std::string active_session_id_;
  std::string active_request_id_;
  std::int64_t next_seq_ = 0;
  std::map<std::int64_t, std::string> pending_;
};

}  // namespace desktop_pet::client
