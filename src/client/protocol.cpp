#include "desktop_pet/client/protocol.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <utility>

namespace desktop_pet::client {
namespace {

bool is_unicode_whitespace(char32_t cp) noexcept {
  // Python str.strip() whitespace: bidi class WS/B/S plus category Zs.
  switch (cp) {
    case 0x0009:
    case 0x000A:
    case 0x000B:
    case 0x000C:
    case 0x000D:
    case 0x001C:
    case 0x001D:
    case 0x001E:
    case 0x001F:
    case 0x0020:
    case 0x0085:
    case 0x00A0:
    case 0x1680:
    case 0x2028:
    case 0x2029:
    case 0x202F:
    case 0x205F:
    case 0x3000:
      return true;
    default:
      return cp >= 0x2000 && cp <= 0x200A;
  }
}

// Decodes one UTF-8 code point at index and advances past it. Rejects overlong
// forms, surrogates, values above U+10FFFF and truncated sequences.
bool decode_utf8(std::string_view text, std::size_t& index, char32_t& cp) noexcept {
  const std::size_t size = text.size();
  const std::size_t start = index;
  if (start >= size) {
    return false;
  }

  const auto first = static_cast<unsigned char>(text[start]);
  if (first < 0x80) {
    cp = first;
    index = start + 1;
    return true;
  }

  std::size_t continuation_count = 0;
  char32_t value = 0;
  unsigned char low = 0x80;
  unsigned char high = 0xBF;
  if (first >= 0xC2 && first <= 0xDF) {
    continuation_count = 1;
    value = first & 0x1F;
  } else if (first >= 0xE0 && first <= 0xEF) {
    continuation_count = 2;
    value = first & 0x0F;
    if (first == 0xE0) {
      low = 0xA0;
    } else if (first == 0xED) {
      high = 0x9F;
    }
  } else if (first >= 0xF0 && first <= 0xF4) {
    continuation_count = 3;
    value = first & 0x07;
    if (first == 0xF0) {
      low = 0x90;
    } else if (first == 0xF4) {
      high = 0x8F;
    }
  } else {
    return false;
  }

  if (start + continuation_count >= size) {
    return false;
  }
  for (std::size_t offset = 1; offset <= continuation_count; ++offset) {
    const auto byte = static_cast<unsigned char>(text[start + offset]);
    const unsigned char min = offset == 1 ? low : 0x80;
    const unsigned char max = offset == 1 ? high : 0xBF;
    if (byte < min || byte > max) {
      return false;
    }
    value = (value << 6) | (byte & 0x3F);
  }

  cp = value;
  index = start + continuation_count + 1;
  return true;
}

bool is_valid_id(std::string_view id) noexcept {
  if (id.empty() || id.size() > kMaxIdChars) {
    return false;
  }
  for (const char raw : id) {
    const auto c = static_cast<unsigned char>(raw);
    const bool allowed = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                         (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!allowed) {
      return false;
    }
  }
  return true;
}

void require_valid_id(std::string_view id, const char* name) {
  if (!is_valid_id(id)) {
    throw ProtocolError(ErrorCode::kInvalidMessage, std::string(name) + " is invalid");
  }
}

// ordered_json keeps object keys in insertion order, so encoded frames stay
// byte-identical to the previous serializer.
using Json = nlohmann::ordered_json;

bool has_exact_fields(const Json& object, std::initializer_list<const char*> fields) {
  if (!object.is_object() || object.size() != fields.size()) {
    return false;
  }
  for (const char* field_name : fields) {
    if (!object.contains(field_name)) {
      return false;
    }
  }
  return true;
}

const Json& field(const Json& object, const char* key) {
  const auto it = object.find(key);
  if (it == object.end()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, std::string("missing field ") + key);
  }
  return *it;
}

std::string json_string(const Json& value) {
  return value.get_ref<const std::string&>();
}

std::optional<std::string> read_id(const Json& value, bool allow_null) {
  if (value.is_null()) {
    if (!allow_null) {
      throw ProtocolError(ErrorCode::kInvalidMessage,
                          "session_id and request_id are required");
    }
    return std::nullopt;
  }
  if (!value.is_string()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "session_id and request_id must be strings");
  }
  std::string id = json_string(value);
  if (!is_valid_id(id)) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "session_id or request_id is invalid");
  }
  return id;
}

Json parse_frame(std::string_view raw) {
  try {
    return Json::parse(raw.begin(), raw.end());
  } catch (const nlohmann::json::exception&) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "invalid JSON");
  }
}

// Duplicate keys are collapsed by the parser (last value wins, matching the
// Python backend); an inflated field count is therefore not detectable here.
std::string serialize_frame(const Json& frame) {
  std::string serialized;
  try {
    serialized = frame.dump();
  } catch (const nlohmann::json::exception&) {
    throw ProtocolError(ErrorCode::kInvalidInput, "text is not valid UTF-8");
  }
  if (serialized.size() > kMaxFrameBytes) {
    throw ProtocolError(ErrorCode::kInvalidInput, "serialized message exceeds 64 KiB");
  }
  return serialized;
}

}  // namespace

ProtocolError::ProtocolError(ErrorCode code, std::string message)
    : std::runtime_error(std::move(message)), code_(code) {}

std::string_view to_string(MessageType type) noexcept {
  switch (type) {
    case MessageType::kUserMessage:
      return "user_message";
    case MessageType::kCancel:
      return "cancel";
    case MessageType::kTextDelta:
      return "text_delta";
    case MessageType::kEmotion:
      return "emotion";
    case MessageType::kDone:
      return "done";
    case MessageType::kError:
      return "error";
  }
  return {};
}

std::string_view to_string(Emotion emotion) noexcept {
  switch (emotion) {
    case Emotion::kNeutral:
      return "neutral";
    case Emotion::kHappy:
      return "happy";
    case Emotion::kSad:
      return "sad";
    case Emotion::kCurious:
      return "curious";
  }
  return {};
}

std::string_view to_string(DoneStatus status) noexcept {
  switch (status) {
    case DoneStatus::kCompleted:
      return "completed";
    case DoneStatus::kCancelled:
      return "cancelled";
  }
  return {};
}

std::string_view to_string(ErrorScope scope) noexcept {
  switch (scope) {
    case ErrorScope::kRequest:
      return "request";
    case ErrorScope::kMessage:
      return "message";
  }
  return {};
}

std::string_view to_string(ErrorCode code) noexcept {
  switch (code) {
    case ErrorCode::kInvalidMessage:
      return "INVALID_MESSAGE";
    case ErrorCode::kUnsupportedVersion:
      return "UNSUPPORTED_VERSION";
    case ErrorCode::kInvalidInput:
      return "INVALID_INPUT";
    case ErrorCode::kSessionBusy:
      return "SESSION_BUSY";
    case ErrorCode::kDuplicateRequest:
      return "DUPLICATE_REQUEST";
    case ErrorCode::kRequestNotFound:
      return "REQUEST_NOT_FOUND";
    case ErrorCode::kModelTimeout:
      return "MODEL_TIMEOUT";
    case ErrorCode::kModelUnavailable:
      return "MODEL_UNAVAILABLE";
    case ErrorCode::kRateLimited:
      return "RATE_LIMITED";
    case ErrorCode::kInternalError:
      return "INTERNAL_ERROR";
  }
  return {};
}

std::optional<ErrorCode> parse_error_code(std::string_view text) noexcept {
  if (text == "INVALID_MESSAGE") {
    return ErrorCode::kInvalidMessage;
  }
  if (text == "UNSUPPORTED_VERSION") {
    return ErrorCode::kUnsupportedVersion;
  }
  if (text == "INVALID_INPUT") {
    return ErrorCode::kInvalidInput;
  }
  if (text == "SESSION_BUSY") {
    return ErrorCode::kSessionBusy;
  }
  if (text == "DUPLICATE_REQUEST") {
    return ErrorCode::kDuplicateRequest;
  }
  if (text == "REQUEST_NOT_FOUND") {
    return ErrorCode::kRequestNotFound;
  }
  if (text == "MODEL_TIMEOUT") {
    return ErrorCode::kModelTimeout;
  }
  if (text == "MODEL_UNAVAILABLE") {
    return ErrorCode::kModelUnavailable;
  }
  if (text == "RATE_LIMITED") {
    return ErrorCode::kRateLimited;
  }
  if (text == "INTERNAL_ERROR") {
    return ErrorCode::kInternalError;
  }
  return std::nullopt;
}

Emotion parse_emotion(std::string_view text) noexcept {
  if (text == "happy") {
    return Emotion::kHappy;
  }
  if (text == "sad") {
    return Emotion::kSad;
  }
  if (text == "curious") {
    return Emotion::kCurious;
  }
  return Emotion::kNeutral;
}

bool is_retryable(ErrorCode code) noexcept {
  switch (code) {
    case ErrorCode::kSessionBusy:
    case ErrorCode::kModelTimeout:
    case ErrorCode::kModelUnavailable:
    case ErrorCode::kRateLimited:
    case ErrorCode::kInternalError:
      return true;
    case ErrorCode::kInvalidMessage:
    case ErrorCode::kUnsupportedVersion:
    case ErrorCode::kInvalidInput:
    case ErrorCode::kDuplicateRequest:
    case ErrorCode::kRequestNotFound:
      return false;
  }
  return false;
}

bool is_valid_utf8(std::string_view text) noexcept {
  std::size_t index = 0;
  while (index < text.size()) {
    char32_t cp = 0;
    if (!decode_utf8(text, index, cp)) {
      return false;
    }
  }
  return true;
}

std::size_t utf8_char_count(std::string_view text) noexcept {
  std::size_t index = 0;
  std::size_t count = 0;
  while (index < text.size()) {
    char32_t cp = 0;
    if (!decode_utf8(text, index, cp)) {
      break;
    }
    ++count;
  }
  return count;
}

std::string trim_unicode_whitespace(std::string_view text) {
  std::size_t index = 0;
  char32_t cp = 0;
  std::size_t begin = 0;
  while (index < text.size() && decode_utf8(text, index, cp) && is_unicode_whitespace(cp)) {
    begin = index;
  }

  std::size_t scan = begin;
  std::size_t end = begin;
  while (scan < text.size() && decode_utf8(text, scan, cp)) {
    if (!is_unicode_whitespace(cp)) {
      end = scan;
    }
  }
  return std::string(text.substr(begin, end - begin));
}

std::string encode_user_message(std::string_view session_id,
                                std::string_view request_id,
                                std::string_view text) {
  require_valid_id(session_id, "session_id");
  require_valid_id(request_id, "request_id");
  if (!is_valid_utf8(text)) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "text is not valid UTF-8");
  }

  const std::string stripped = trim_unicode_whitespace(text);
  const std::size_t chars = utf8_char_count(stripped);
  if (chars == 0 || chars > kMaxTextChars) {
    throw ProtocolError(ErrorCode::kInvalidInput, "text must be 1..8000 characters");
  }

  Json payload = Json::object();
  payload["text"] = stripped;

  Json frame = Json::object();
  frame["protocol_version"] = std::string(kProtocolVersion);
  frame["session_id"] = std::string(session_id);
  frame["request_id"] = std::string(request_id);
  frame["type"] = std::string("user_message");
  frame["payload"] = std::move(payload);
  return serialize_frame(frame);
}

std::string encode_cancel(std::string_view session_id, std::string_view request_id) {
  require_valid_id(session_id, "session_id");
  require_valid_id(request_id, "request_id");

  Json frame = Json::object();
  frame["protocol_version"] = std::string(kProtocolVersion);
  frame["session_id"] = std::string(session_id);
  frame["request_id"] = std::string(request_id);
  frame["type"] = std::string("cancel");
  frame["payload"] = Json::object();
  return serialize_frame(frame);
}

ServerMessage decode_server_message(std::string_view raw) {
  if (raw.size() > kMaxFrameBytes) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "message exceeds 64 KiB");
  }
  if (!is_valid_utf8(raw)) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "message is not valid UTF-8");
  }

  const Json frame = parse_frame(raw);
  if (!frame.is_object()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "message must be a JSON object");
  }
  if (!has_exact_fields(frame,
                        {"protocol_version", "session_id", "request_id", "type", "payload"})) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "missing or unknown top-level field");
  }

  const Json& version = field(frame, "protocol_version");
  if (!version.is_string()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "protocol_version must be a string");
  }
  const std::string version_text = json_string(version);
  if (std::string_view(version_text) != kProtocolVersion) {
    throw ProtocolError(ErrorCode::kUnsupportedVersion, "unsupported protocol version");
  }

  const Json& type_value = field(frame, "type");
  if (!type_value.is_string()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "type must be a string");
  }
  const std::string type_text = json_string(type_value);
  const std::string_view type = type_text;

  ServerMessage message;
  if (type == "text_delta") {
    message.type = MessageType::kTextDelta;
  } else if (type == "emotion") {
    message.type = MessageType::kEmotion;
  } else if (type == "done") {
    message.type = MessageType::kDone;
  } else if (type == "error") {
    message.type = MessageType::kError;
  } else {
    throw ProtocolError(ErrorCode::kInvalidMessage, "unexpected server message type");
  }

  const bool is_error = message.type == MessageType::kError;
  message.session_id = read_id(field(frame, "session_id"), is_error);
  message.request_id = read_id(field(frame, "request_id"), is_error);

  const Json& payload = field(frame, "payload");
  if (!payload.is_object()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "payload must be an object");
  }

  if (message.type == MessageType::kTextDelta) {
    if (!has_exact_fields(payload, {"seq", "text"})) {
      throw ProtocolError(ErrorCode::kInvalidMessage, "invalid text_delta payload");
    }
    const Json& seq = field(payload, "seq");
    if (!seq.is_number_integer()) {
      throw ProtocolError(ErrorCode::kInvalidMessage, "seq must be a non-negative integer");
    }
    std::int64_t seq_value = 0;
    if (seq.is_number_unsigned()) {
      // Values above INT64_MAX would wrap when converted; reject them instead.
      const auto raw_seq = seq.get<std::uint64_t>();
      if (raw_seq > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        throw ProtocolError(ErrorCode::kInvalidMessage, "seq must be a non-negative integer");
      }
      seq_value = static_cast<std::int64_t>(raw_seq);
    } else {
      seq_value = seq.get<std::int64_t>();
      if (seq_value < 0) {
        throw ProtocolError(ErrorCode::kInvalidMessage, "seq must be a non-negative integer");
      }
    }
    const Json& text = field(payload, "text");
    if (!text.is_string()) {
      throw ProtocolError(ErrorCode::kInvalidMessage, "text must be a string");
    }
    message.seq = seq_value;
    message.text = json_string(text);
    if (message.text.empty() || !is_valid_utf8(message.text)) {
      throw ProtocolError(ErrorCode::kInvalidMessage, "text must be a non-empty UTF-8 string");
    }
    return message;
  }

  if (message.type == MessageType::kEmotion) {
    // Missing, non-string or unknown values fall back to neutral.
    if (payload.contains("value") && field(payload, "value").is_string()) {
      message.emotion = parse_emotion(json_string(field(payload, "value")));
    }
    return message;
  }

  if (message.type == MessageType::kDone) {
    if (!has_exact_fields(payload, {"status"})) {
      throw ProtocolError(ErrorCode::kInvalidMessage, "invalid done payload");
    }
    const Json& status = field(payload, "status");
    if (!status.is_string()) {
      throw ProtocolError(ErrorCode::kInvalidMessage, "status must be a string");
    }
    const std::string status_string = json_string(status);
    const std::string_view status_text = status_string;
    if (status_text == "completed") {
      message.done_status = DoneStatus::kCompleted;
    } else if (status_text == "cancelled") {
      message.done_status = DoneStatus::kCancelled;
    } else {
      throw ProtocolError(ErrorCode::kInvalidMessage, "invalid done status");
    }
    return message;
  }

  if (!has_exact_fields(payload, {"code", "message", "retryable", "scope"})) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "invalid error payload");
  }

  const Json& code = field(payload, "code");
  if (!code.is_string()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "error code must be a string");
  }
  const auto parsed_code = parse_error_code(json_string(code));
  if (!parsed_code.has_value()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "unknown error code");
  }
  message.error_code = *parsed_code;

  const Json& error_message = field(payload, "message");
  if (!error_message.is_string()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "error message must be a string");
  }
  message.error_message = json_string(error_message);
  if (!is_valid_utf8(message.error_message)) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "error message is not valid UTF-8");
  }

  const Json& retryable = field(payload, "retryable");
  if (!retryable.is_boolean()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "retryable must be a boolean");
  }
  message.retryable = retryable.get<bool>();

  const Json& scope = field(payload, "scope");
  if (!scope.is_string()) {
    throw ProtocolError(ErrorCode::kInvalidMessage, "scope must be a string");
  }
  const std::string scope_string = json_string(scope);
  const std::string_view scope_text = scope_string;
  if (scope_text == "request") {
    message.error_scope = ErrorScope::kRequest;
  } else if (scope_text == "message") {
    message.error_scope = ErrorScope::kMessage;
  } else {
    throw ProtocolError(ErrorCode::kInvalidMessage, "invalid error scope");
  }
  return message;
}

}  // namespace desktop_pet::client
