#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

// C++ mirror of src/ai_service/protocol/models.py for protocol v0.1.
namespace desktop_pet::client {

inline constexpr std::string_view kProtocolVersion = "0.1";
inline constexpr std::size_t kMaxTextChars = 8000;
inline constexpr std::size_t kMaxIdChars = 64;
inline constexpr std::size_t kMaxFrameBytes = 64 * 1024;

enum class MessageType {
  kUserMessage,
  kCancel,
  kTextDelta,
  kEmotion,
  kDone,
  kError,
};

enum class Emotion {
  kNeutral,
  kHappy,
  kSad,
  kCurious,
};

enum class DoneStatus {
  kCompleted,
  kCancelled,
};

enum class ErrorScope {
  kRequest,
  kMessage,
};

enum class ErrorCode {
  kInvalidMessage,
  kUnsupportedVersion,
  kInvalidInput,
  kSessionBusy,
  kDuplicateRequest,
  kRequestNotFound,
  kModelTimeout,
  kModelUnavailable,
  kRateLimited,
  kInternalError,
};

std::string_view to_string(MessageType type) noexcept;
std::string_view to_string(Emotion emotion) noexcept;
std::string_view to_string(DoneStatus status) noexcept;
std::string_view to_string(ErrorScope scope) noexcept;
std::string_view to_string(ErrorCode code) noexcept;

// Unknown values are not returned as errors: error codes parse to nullopt,
// emotions fall back to neutral as required by the protocol.
std::optional<ErrorCode> parse_error_code(std::string_view text) noexcept;
Emotion parse_emotion(std::string_view text) noexcept;
bool is_retryable(ErrorCode code) noexcept;

class ProtocolError : public std::runtime_error {
 public:
  ProtocolError(ErrorCode code, std::string message);

  ErrorCode code() const noexcept { return code_; }

 private:
  ErrorCode code_;
};

// Client -> server. Throws ProtocolError for invalid IDs, invalid UTF-8,
// empty or over-long text, or an output frame above 64 KiB.
std::string encode_user_message(std::string_view session_id,
                                std::string_view request_id,
                                std::string_view text);
std::string encode_cancel(std::string_view session_id, std::string_view request_id);

// Server -> client. Only text_delta, emotion, done and error are accepted.
// Throws ProtocolError for malformed JSON, unsupported versions, invalid
// fields or a raw frame above 64 KiB.
struct ServerMessage {
  MessageType type = MessageType::kError;
  std::optional<std::string> session_id;  // null only for message-level errors
  std::optional<std::string> request_id;

  // text_delta
  std::int64_t seq = 0;
  std::string text;

  // emotion; unknown or missing values fall back to neutral
  Emotion emotion = Emotion::kNeutral;

  // done
  DoneStatus done_status = DoneStatus::kCompleted;

  // error
  ErrorCode error_code = ErrorCode::kInvalidMessage;
  std::string error_message;
  bool retryable = false;
  ErrorScope error_scope = ErrorScope::kMessage;
};

ServerMessage decode_server_message(std::string_view raw);

// Shared validation helpers. Text limits count Unicode code points, matching
// Python len() after Python-compatible whitespace trimming.
std::string trim_unicode_whitespace(std::string_view text);
bool is_valid_utf8(std::string_view text) noexcept;
std::size_t utf8_char_count(std::string_view text) noexcept;

}  // namespace desktop_pet::client
