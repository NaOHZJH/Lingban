#include "desktop_pet/client/controller.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <utility>

namespace desktop_pet::client {
namespace {

std::uint64_t MakeSeed() {
  std::random_device device;
  std::uint64_t seed = static_cast<std::uint64_t>(device());
  seed = (seed << 32) ^ static_cast<std::uint64_t>(device());
  seed ^= static_cast<std::uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count());
  return seed;
}

}  // namespace

ConversationController::ConversationController(ControllerTransport transport,
                                               ControllerOptions options)
    : transport_(std::move(transport)),
      options_(std::move(options)),
      events_(options_.event_queue_capacity),
      session_id_(options_.session_id),
      rng_(MakeSeed()) {
  if (options_.max_pending_deltas == 0) {
    options_.max_pending_deltas = 1;
  }
  if (session_id_.empty()) {
    session_id_ = MakeId("sess_");
  }
}

bool ConversationController::SendText(std::string_view text) {
  if (faulted_ || !connected_ || phase_ != Phase::kIdle) {
    return false;
  }

  const std::string request_id = MakeId("req_");
  std::string frame;
  try {
    frame = encode_user_message(session_id_, request_id, text);
  } catch (const ProtocolError& error) {
    EmitLocalError(error.code(), error.what());
    return false;
  }

  active_session_id_ = session_id_;
  active_request_id_ = request_id;
  phase_ = Phase::kWaiting;
  cancel_sent_ = false;
  next_seq_ = 0;
  seq_exhausted_ = false;
  resync_seq_ = false;
  pending_.clear();
  if (transport_.send) {
    transport_.send(std::move(frame));
  }
  return true;
}

bool ConversationController::CancelActive() {
  if (faulted_ || !connected_ || phase_ != Phase::kWaiting) {
    return false;
  }

  std::string frame;
  try {
    frame = encode_cancel(active_session_id_, active_request_id_);
  } catch (const ProtocolError& error) {
    EmitLocalError(error.code(), error.what());
    return false;
  }

  // Fragments are filtered from this point; the terminal event is still
  // accepted to resolve the completion/cancel race in either direction.
  phase_ = Phase::kCancelling;
  cancel_sent_ = true;
  pending_.clear();
  if (transport_.send) {
    transport_.send(std::move(frame));
  }
  return true;
}

void ConversationController::HandleBackendEvent(const BackendEvent& event) {
  if (faulted_) {
    return;  // a queue fault already ended this controller's connection
  }
  switch (event.type) {
    case BackendEvent::Type::kConnected: {
      connected_ = true;
      ControllerEvent out;
      out.type = ControllerEvent::Type::kConnected;
      Emit(std::move(out), true);
      return;
    }
    case BackendEvent::Type::kDisconnected:
      HandleDisconnect(event);
      return;
    case BackendEvent::Type::kText:
      HandleRawText(event.text);
      return;
  }
}

void ConversationController::HandleDisconnect(const BackendEvent& event) {
  connected_ = false;
  ControllerEvent out;
  out.type = ControllerEvent::Type::kDisconnected;
  out.disconnect_reason = event.reason;
  out.disconnect_detail = event.detail;
  if (phase_ != Phase::kIdle) {
    out.session_id = active_session_id_;
    out.request_id = active_request_id_;
  }
  // Disconnection ends the wait without inventing a protocol terminal frame.
  ClearActive();
  Emit(std::move(out), true);
}

void ConversationController::HandleRawText(std::string_view raw) {
  ServerMessage message;
  try {
    message = decode_server_message(raw);
  } catch (const ProtocolError& error) {
    EmitLocalError(error.code(), error.what());
    // Continuing would leave an accepted request without a reliable terminal.
    if (transport_.close) {
      transport_.close();
    }
    return;
  }
  HandleServerMessage(message);
}

void ConversationController::HandleServerMessage(const ServerMessage& message) {
  switch (message.type) {
    case MessageType::kTextDelta: {
      if (phase_ == Phase::kIdle || !MatchesActive(message)) {
        return;
      }
      if (cancel_sent_) {
        // Cancellation filters fragments, but keep sequence bookkeeping so a
        // rejected cancel can resume the still-running request without
        // treating the suppressed window as a cache gap.
        AdvancePast(message.seq);
        return;
      }
      BufferDelta(message.seq, message.text);
      return;
    }
    case MessageType::kEmotion: {
      if (phase_ == Phase::kIdle || cancel_sent_ || !MatchesActive(message)) {
        return;
      }
      ControllerEvent out;
      out.type = ControllerEvent::Type::kEmotion;
      out.session_id = message.session_id;
      out.request_id = message.request_id;
      out.emotion = message.emotion;
      Emit(std::move(out), false);
      return;
    }
    case MessageType::kDone: {
      if (phase_ == Phase::kIdle || !MatchesActive(message)) {
        return;
      }
      if (!cancel_sent_ && !pending_.empty()) {
        // A terminal with buffered out-of-order fragments has a hole; emitting
        // them would skip text and then falsely report success.
        LocalProtocolFault(ErrorCode::kInvalidMessage,
                           "done received with missing text_delta seq");
        return;
      }
      pending_.clear();
      ControllerEvent out;
      out.type = ControllerEvent::Type::kDone;
      out.session_id = message.session_id;
      out.request_id = message.request_id;
      out.done_status = message.done_status;
      Emit(std::move(out), true);
      ClearActive();
      return;
    }
    case MessageType::kError:
      HandleError(message);
      return;
    default:
      return;
  }
}

void ConversationController::HandleError(const ServerMessage& message) {
  const bool matches_active =
      phase_ != Phase::kIdle && message.request_id.has_value() &&
      *message.request_id == active_request_id_ &&
      (!message.session_id.has_value() ||
       *message.session_id == active_session_id_);

  const auto emit_error = [&](bool keeps_active) {
    ControllerEvent out;
    out.type = ControllerEvent::Type::kError;
    out.session_id = message.session_id;
    out.request_id = message.request_id;
    out.error_code = message.error_code;
    out.error_message = message.error_message;
    out.retryable = message.retryable;
    out.error_scope = message.error_scope;
    out.keeps_active_request = keeps_active;
    Emit(std::move(out), true);
  };

  if (message.error_scope == ErrorScope::kRequest) {
    // Request-scope errors are terminals only for the request they target.
    // Buffered fragments belong to a sequence with a hole; never flush them.
    if (!matches_active) {
      return;
    }
    emit_error(false);
    pending_.clear();
    ClearActive();
    return;
  }

  // Message-level errors never end another request. A duplicate request id is
  // the explicit special case: the original request with that id keeps running.
  // REQUEST_NOT_FOUND rejects cancel, not the original input.
  const bool keep = !matches_active || message.error_code == ErrorCode::kDuplicateRequest ||
                    message.error_code == ErrorCode::kRequestNotFound;
  emit_error(keep && has_active_request());
  if (keep) {
    return;
  }
  pending_.clear();
  ClearActive();
}

void ConversationController::BufferDelta(std::int64_t seq,
                                         const std::string& text) {
  if (resync_seq_) {
    // Deliberate restart after a rejected cancel, not a silent overflow skip.
    resync_seq_ = false;
    if (seq_exhausted_ || seq > next_seq_) {
      seq_exhausted_ = false;
      next_seq_ = seq;
    }
  }
  if (seq_exhausted_ || seq < next_seq_) {
    return;  // exhausted / duplicate or already delivered
  }
  if (seq > next_seq_) {
    // shortcut: bound is fragment count; protocol frames cap each entry at
    // 64 KiB, so the cache is still bounded in bytes.
    if (pending_.find(seq) != pending_.end()) { return; }
    if (pending_.size() >= options_.max_pending_deltas) {
      // Dropping and later skipping the hole would make a successful done lie.
      LocalProtocolFault(ErrorCode::kInvalidMessage,
                         "text_delta reorder cache overflow");
      return;
    }
    if (pending_.find(seq) == pending_.end()) {
      pending_.emplace(seq, text);
    }
    return;
  }

  EmitDelta(seq, text);
  if (faulted_) {
    return;
  }
  AdvancePast(seq);
  DrainPending();
}

void ConversationController::AdvancePast(std::int64_t seq) {
  if (seq < next_seq_ || seq_exhausted_) {
    return;
  }
  if (seq == std::numeric_limits<std::int64_t>::max()) {
    seq_exhausted_ = true;
  } else {
    next_seq_ = seq + 1;
  }
}

void ConversationController::DrainPending() {
  while (!faulted_ && !seq_exhausted_) {
    auto next = pending_.find(next_seq_);
    if (next == pending_.end()) {
      return;
    }
    EmitDelta(next->first, next->second);
    if (faulted_) {
      return;
    }
    AdvancePast(next->first);
    pending_.erase(next);
  }
}

void ConversationController::EmitDelta(std::int64_t seq,
                                       const std::string& text) {
  ControllerEvent out;
  out.type = ControllerEvent::Type::kTextDelta;
  out.session_id = active_session_id_;
  out.request_id = active_request_id_;
  out.seq = seq;
  out.text = text;
  Emit(std::move(out), false);
}

void ConversationController::Emit(ControllerEvent event, bool critical) {
  if (faulted_) {
    return;
  }
  const std::size_t dropped_before = events_.dropped();
  const bool pushed = events_.Push(std::move(event), critical);
  if (!pushed || events_.dropped() != dropped_before) {
    // Any eviction or rejection loses a text or terminal event; disconnecting
    // is the only non-silent outcome. EnterFault clears the backlog and posts
    // one consumable fault in its place.
    EnterFault("controller event queue overflow");
  }
}

void ConversationController::LocalProtocolFault(ErrorCode code,
                                                std::string message) {
  EmitLocalError(code, std::move(message));
  if (faulted_) {
    return;
  }
  // End the wait and stop the connection so a later done cannot report success.
  connected_ = false;
  ClearActive();
  if (transport_.close) {
    transport_.close();
  }
}

void ConversationController::EnterFault(std::string detail) {
  if (faulted_) {
    return;
  }
  faulted_ = true;
  connected_ = false;
  events_.Clear();
  ControllerEvent fault;
  fault.type = ControllerEvent::Type::kDisconnected;
  if (phase_ != Phase::kIdle) {
    fault.session_id = active_session_id_;
    fault.request_id = active_request_id_;
  }
  ClearActive();
  fault.disconnect_reason = BackendEvent::DisconnectReason::kEventQueueOverflow;
  fault.disconnect_detail = std::move(detail);
  events_.Push(std::move(fault), true);
  if (transport_.close) {
    transport_.close();
  }
}

void ConversationController::EmitLocalError(ErrorCode code,
                                            std::string message) {
  ControllerEvent out;
  out.type = ControllerEvent::Type::kError;
  out.error_code = code;
  out.error_message = std::move(message);
  out.retryable = is_retryable(code);
  out.error_scope = ErrorScope::kMessage;
  if (phase_ != Phase::kIdle) {
    out.session_id = active_session_id_;
    out.request_id = active_request_id_;
  }
  Emit(std::move(out), true);
}

bool ConversationController::MatchesActive(
    const ServerMessage& message) const noexcept {
  return phase_ != Phase::kIdle && message.session_id.has_value() &&
         message.request_id.has_value() &&
         *message.session_id == active_session_id_ &&
         *message.request_id == active_request_id_;
}

void ConversationController::ClearActive() {
  phase_ = Phase::kIdle;
  cancel_sent_ = false;
  active_session_id_.clear();
  active_request_id_.clear();
  next_seq_ = 0;
  seq_exhausted_ = false;
  resync_seq_ = false;
  pending_.clear();
}

std::string ConversationController::MakeId(std::string_view prefix) {
  static constexpr char kHex[] = "0123456789abcdef";
  const std::uint64_t value = rng_();
  std::string id(prefix);
  id.reserve(prefix.size() + 16);
  for (int shift = 60; shift >= 0; shift -= 4) {
    id.push_back(kHex[(value >> shift) & 0x0F]);
  }
  return id;
}

}  // namespace desktop_pet::client
