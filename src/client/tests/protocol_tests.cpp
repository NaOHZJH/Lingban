#include <boost/json.hpp>
#include <boost/system/error_code.hpp>

#include <cstddef>
#include <exception>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

#include "desktop_pet/client/protocol.hpp"

namespace client = desktop_pet::client;

namespace {

int g_failures = 0;

void check(bool condition, std::string_view what, int line) {
  if (!condition) {
    std::cerr << "line " << line << ": check failed: " << what << "\n";
    ++g_failures;
  }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

template <typename Fn>
void check_protocol_error(Fn&& fn,
                          client::ErrorCode expected,
                          int line,
                          std::string_view what) {
  try {
    fn();
  } catch (const client::ProtocolError& error) {
    if (error.code() != expected) {
      std::cerr << "line " << line << ": " << what << ": got "
                << client::to_string(error.code()) << ", expected "
                << client::to_string(expected) << "\n";
      ++g_failures;
    }
    return;
  } catch (const std::exception& error) {
    std::cerr << "line " << line << ": " << what
              << ": unexpected exception: " << error.what() << "\n";
    ++g_failures;
    return;
  } catch (...) {
    std::cerr << "line " << line << ": " << what << ": unexpected exception\n";
    ++g_failures;
    return;
  }
  std::cerr << "line " << line << ": " << what << ": expected ProtocolError\n";
  ++g_failures;
}

#define CHECK_THROWS_CODE(expected_code, ...) \
  check_protocol_error([&] { (void)(__VA_ARGS__); }, (expected_code), __LINE__, #__VA_ARGS__)

std::string quoted(std::string_view value) {
  return "\"" + std::string(value) + "\"";
}

std::string make_frame(std::string_view session_id_json,
                       std::string_view request_id_json,
                       std::string_view type,
                       std::string_view payload_json) {
  return "{\"protocol_version\":\"0.1\",\"session_id\":" + std::string(session_id_json) +
         ",\"request_id\":" + std::string(request_id_json) + ",\"type\":\"" +
         std::string(type) + "\",\"payload\":" + std::string(payload_json) + "}";
}

boost::json::object parse_object(std::string_view text, int line) {
  boost::system::error_code ec;
  const boost::json::value value =
      boost::json::parse(boost::json::string_view(text.data(), text.size()), ec);
  if (ec || !value.is_object()) {
    std::cerr << "line " << line << ": encoded output is not a JSON object\n";
    ++g_failures;
    return {};
  }
  return value.as_object();
}

std::string string_field(const boost::json::object& object, const char* key, int line) {
  const boost::json::value* value = object.if_contains(key);
  if (value == nullptr) {
    std::cerr << "line " << line << ": missing field " << key << "\n";
    ++g_failures;
    return {};
  }
  if (!value->is_string()) {
    std::cerr << "line " << line << ": field " << key << " is not a string\n";
    ++g_failures;
    return {};
  }
  const auto& text = value->as_string();
  return std::string(text.c_str(), text.size());
}

std::string text_field(const std::string& raw, int line) {
  const auto frame = parse_object(raw, line);
  const boost::json::value* payload = frame.if_contains("payload");
  if (payload == nullptr || !payload->is_object()) {
    std::cerr << "line " << line << ": missing payload object\n";
    ++g_failures;
    return {};
  }
  return string_field(payload->as_object(), "text", line);
}

void test_encode_user_message() {
  const std::string raw = client::encode_user_message("sess_1", "req_1", u8"  你好  ");
  const auto frame = parse_object(raw, __LINE__);
  CHECK(frame.size() == 5u);
  CHECK(string_field(frame, "protocol_version", __LINE__) == "0.1");
  CHECK(string_field(frame, "session_id", __LINE__) == "sess_1");
  CHECK(string_field(frame, "request_id", __LINE__) == "req_1");
  CHECK(string_field(frame, "type", __LINE__) == "user_message");
  CHECK(text_field(raw, __LINE__) == u8"你好");
}

void test_encode_cancel() {
  const std::string raw = client::encode_cancel("sess_1", "req_1");
  const auto frame = parse_object(raw, __LINE__);
  CHECK(frame.size() == 5u);
  CHECK(string_field(frame, "type", __LINE__) == "cancel");
  const boost::json::value* payload = frame.if_contains("payload");
  CHECK(payload != nullptr);
  if (payload != nullptr) {
    CHECK(payload->is_object());
    CHECK(payload->is_object() && payload->as_object().size() == 0u);
  }
}

void test_text_limits_and_frame_size() {
  std::string chinese;
  for (int i = 0; i < 8000; ++i) {
    chinese += u8"你";
  }
  const std::string raw = client::encode_user_message("s", "r", chinese);
  CHECK(raw.size() <= client::kMaxFrameBytes);
  CHECK(client::utf8_char_count(text_field(raw, __LINE__)) == 8000u);
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidInput,
                    client::encode_user_message("s", "r", chinese + u8"你"));

  std::string emoji;
  for (int i = 0; i < 8000; ++i) {
    emoji += u8"\U0001F600";
  }
  CHECK(client::utf8_char_count(emoji) == 8000u);
  CHECK(!client::encode_user_message("s", "r", emoji).empty());
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidInput,
                    client::encode_user_message("s", "r", emoji + u8"\U0001F600"));

  // Control characters escape to six bytes each, so this still fits 64 KiB.
  const std::string controls(8000, '\x01');
  const std::string controls_raw = client::encode_user_message("s", "r", controls);
  CHECK(controls_raw.size() <= client::kMaxFrameBytes);
}

void test_trim_whitespace() {
  CHECK(client::trim_unicode_whitespace(u8"　你好　") == u8"你好");
  CHECK(client::trim_unicode_whitespace(u8"\t\n\r   中 文　") == u8"中 文");
  CHECK(client::trim_unicode_whitespace(u8" 　  ") == "");
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidInput,
                    client::encode_user_message("s", "r", u8"　 \t"));
}

void test_invalid_utf8() {
  const std::string truncated("\xE4\xBD", 2);
  const std::string overlong("\xC0\xAF", 2);
  const std::string surrogate("\xED\xA0\x80", 3);
  const std::string too_large("\xF4\x90\x80\x80", 4);
  const std::string bad_continuation("\xE4\x28\xA1", 3);

  CHECK(client::is_valid_utf8(u8"你好😀"));
  CHECK(!client::is_valid_utf8(truncated));
  CHECK(!client::is_valid_utf8(overlong));
  CHECK(!client::is_valid_utf8(surrogate));
  CHECK(!client::is_valid_utf8(too_large));
  CHECK(!client::is_valid_utf8(bad_continuation));

  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    client::encode_user_message("s", "r", truncated));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    client::encode_user_message("s", "r", overlong));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    client::encode_user_message("s", "r", surrogate));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    client::encode_user_message("s", "r", too_large));

  std::string payload = "{\"seq\":0,\"text\":\"";
  payload += truncated;
  payload += "\"}";
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(
          make_frame(quoted("s"), quoted("r"), "text_delta", payload)));
}

void test_invalid_ids() {
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    client::encode_user_message("", "r", "x"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    client::encode_user_message("s", "", "x"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    client::encode_user_message("bad id", "r", "x"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    client::encode_user_message(std::string(65, 'a'), "r", "x"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    client::encode_user_message(u8"会话", "r", "x"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage, client::encode_cancel("s", "a/b"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage, client::encode_cancel("s", "a.b"));

  const std::string max_id(64, 'a');
  CHECK(!client::encode_user_message(max_id, max_id, "x").empty());
}

void test_decode_text_delta() {
  const auto message = client::decode_server_message(
      make_frame(quoted("sess_1"), quoted("req_1"), "text_delta",
                 u8R"({"seq":0,"text":"你好"})"));
  CHECK(message.type == client::MessageType::kTextDelta);
  CHECK(message.session_id.has_value() && *message.session_id == "sess_1");
  CHECK(message.request_id.has_value() && *message.request_id == "req_1");
  CHECK(message.seq == 0);
  CHECK(message.text == u8"你好");

  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(make_frame(quoted("s"), quoted("r"), "text_delta",
                                               R"({"seq":-1,"text":"x"})")));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(make_frame(quoted("s"), quoted("r"), "text_delta",
                                               R"({"seq":"0","text":"x"})")));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(make_frame(quoted("s"), quoted("r"), "text_delta",
                                               R"({"seq":0,"text":""})")));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(make_frame(quoted("s"), quoted("r"), "text_delta",
                                               R"({"seq":0})")));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(make_frame(quoted("s"), quoted("r"), "text_delta",
                                               R"({"seq":0,"text":"x","extra":1})")));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(make_frame("null", quoted("r"), "text_delta",
                                               R"({"seq":0,"text":"x"})")));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(make_frame(quoted("bad id"), quoted("r"), "text_delta",
                                               R"({"seq":0,"text":"x"})")));
}

void test_emotion_fallback() {
  using client::Emotion;
  CHECK(client::parse_emotion("neutral") == Emotion::kNeutral);
  CHECK(client::parse_emotion("happy") == Emotion::kHappy);
  CHECK(client::parse_emotion("sad") == Emotion::kSad);
  CHECK(client::parse_emotion("curious") == Emotion::kCurious);
  CHECK(client::parse_emotion("angry") == Emotion::kNeutral);

  const auto decode = [](std::string_view payload) {
    return client::decode_server_message(
        make_frame(quoted("s"), quoted("r"), "emotion", payload));
  };
  CHECK(decode(R"({"value":"neutral"})").emotion == Emotion::kNeutral);
  CHECK(decode(R"({"value":"happy"})").emotion == Emotion::kHappy);
  CHECK(decode(R"({"value":"sad"})").emotion == Emotion::kSad);
  CHECK(decode(R"({"value":"curious"})").emotion == Emotion::kCurious);
  CHECK(decode(R"({"value":"angry"})").emotion == Emotion::kNeutral);
  CHECK(decode(R"({})").emotion == Emotion::kNeutral);
  CHECK(decode(R"({"value":42})").emotion == Emotion::kNeutral);
}

void test_decode_done() {
  const auto decode = [](std::string_view payload) {
    return client::decode_server_message(
        make_frame(quoted("s"), quoted("r"), "done", payload));
  };
  CHECK(decode(R"({"status":"completed"})").done_status == client::DoneStatus::kCompleted);
  CHECK(decode(R"({"status":"cancelled"})").done_status == client::DoneStatus::kCancelled);
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage, decode(R"({"status":"failed"})"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage, decode(R"({})"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage, decode(R"({"status":"completed","extra":1})"));
}

void test_decode_error() {
  const auto message = client::decode_server_message(
      make_frame("null", "null", "error",
                 R"({"code":"INVALID_MESSAGE","message":"bad","retryable":false,"scope":"message"})"));
  CHECK(message.type == client::MessageType::kError);
  CHECK(!message.session_id.has_value());
  CHECK(!message.request_id.has_value());
  CHECK(message.error_code == client::ErrorCode::kInvalidMessage);
  CHECK(message.error_message == "bad");
  CHECK(!message.retryable);
  CHECK(message.error_scope == client::ErrorScope::kMessage);

  const auto partial = client::decode_server_message(
      make_frame(quoted("sess_1"), "null", "error",
                 R"({"code":"SESSION_BUSY","message":"busy","retryable":true,"scope":"message"})"));
  CHECK(partial.session_id.has_value() && *partial.session_id == "sess_1");
  CHECK(!partial.request_id.has_value());
  CHECK(partial.error_code == client::ErrorCode::kSessionBusy);
  CHECK(partial.retryable);
  CHECK(partial.error_scope == client::ErrorScope::kMessage);

  const auto request = client::decode_server_message(
      make_frame(quoted("sess_1"), quoted("req_1"), "error",
                 R"({"code":"MODEL_TIMEOUT","message":"timeout","retryable":true,"scope":"request"})"));
  CHECK(request.error_scope == client::ErrorScope::kRequest);
  CHECK(request.error_code == client::ErrorCode::kModelTimeout);

  const auto decode = [](std::string_view payload) {
    return client::decode_server_message(
        make_frame("null", "null", "error", payload));
  };
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    decode(R"({"code":"NOT_A_CODE","message":"x","retryable":false,"scope":"message"})"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    decode(R"({"code":"INVALID_MESSAGE","message":"x","retryable":"false","scope":"message"})"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    decode(R"({"code":"INVALID_MESSAGE","message":"x","retryable":false,"scope":"session"})"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    decode(R"({"code":"INVALID_MESSAGE","message":"x","retryable":false})"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    decode(R"({"code":"INVALID_MESSAGE","message":"x","retryable":false,"scope":"message","extra":1})"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    decode(R"({"code":1,"message":"x","retryable":false,"scope":"message"})"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    decode(R"({"code":"INVALID_MESSAGE","message":1,"retryable":false,"scope":"message"})"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    decode(R"({"code":"INVALID_MESSAGE","message":"x","retryable":false,"scope":1})"));
}

void test_decode_rejects() {
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage, client::decode_server_message("{"));
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage, client::decode_server_message("[]"));
  CHECK_THROWS_CODE(
      client::ErrorCode::kUnsupportedVersion,
      client::decode_server_message(
          R"({"protocol_version":"9.9","session_id":"s","request_id":"r","type":"done","payload":{"status":"completed"}})"));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(
          R"({"session_id":"s","request_id":"r","type":"done","payload":{"status":"completed"}})"));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(
          R"({"protocol_version":1,"session_id":"s","request_id":"r","type":"done","payload":{"status":"completed"}})"));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(
          R"({"protocol_version":"0.1","session_id":"s","request_id":"r","type":"done","payload":{"status":"completed"},"extra":1})"));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(
          make_frame(quoted("s"), quoted("r"), "user_message", R"({"text":"x"})")));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(
          make_frame(quoted("s"), quoted("r"), "cancel", "{}")));
  CHECK_THROWS_CODE(
      client::ErrorCode::kInvalidMessage,
      client::decode_server_message(
          make_frame(quoted("s"), quoted("r"), "done", "[]")));
}

void test_frame_limit() {
  std::string payload = R"({"seq":0,"text":")";
  payload.append(client::kMaxFrameBytes, 'a');
  payload += R"("})";
  const std::string raw = make_frame(quoted("s"), quoted("r"), "text_delta", payload);
  CHECK(raw.size() > client::kMaxFrameBytes);
  CHECK_THROWS_CODE(client::ErrorCode::kInvalidMessage,
                    client::decode_server_message(raw));
}

void test_helper_mappings() {
  using client::DoneStatus;
  using client::Emotion;
  using client::ErrorCode;
  using client::ErrorScope;
  using client::MessageType;

  CHECK(client::to_string(MessageType::kUserMessage) == "user_message");
  CHECK(client::to_string(MessageType::kCancel) == "cancel");
  CHECK(client::to_string(MessageType::kTextDelta) == "text_delta");
  CHECK(client::to_string(MessageType::kEmotion) == "emotion");
  CHECK(client::to_string(MessageType::kDone) == "done");
  CHECK(client::to_string(MessageType::kError) == "error");
  CHECK(client::to_string(Emotion::kNeutral) == "neutral");
  CHECK(client::to_string(Emotion::kHappy) == "happy");
  CHECK(client::to_string(Emotion::kSad) == "sad");
  CHECK(client::to_string(Emotion::kCurious) == "curious");
  CHECK(client::to_string(DoneStatus::kCompleted) == "completed");
  CHECK(client::to_string(DoneStatus::kCancelled) == "cancelled");
  CHECK(client::to_string(ErrorScope::kRequest) == "request");
  CHECK(client::to_string(ErrorScope::kMessage) == "message");

  const ErrorCode codes[] = {
      ErrorCode::kInvalidMessage,   ErrorCode::kUnsupportedVersion,
      ErrorCode::kInvalidInput,     ErrorCode::kSessionBusy,
      ErrorCode::kDuplicateRequest, ErrorCode::kRequestNotFound,
      ErrorCode::kModelTimeout,     ErrorCode::kModelUnavailable,
      ErrorCode::kRateLimited,      ErrorCode::kInternalError,
  };
  for (const ErrorCode code : codes) {
    const auto parsed = client::parse_error_code(client::to_string(code));
    CHECK(parsed.has_value() && *parsed == code);
  }
  CHECK(!client::parse_error_code("NOT_A_CODE").has_value());

  CHECK(client::is_retryable(ErrorCode::kSessionBusy));
  CHECK(client::is_retryable(ErrorCode::kModelTimeout));
  CHECK(client::is_retryable(ErrorCode::kModelUnavailable));
  CHECK(client::is_retryable(ErrorCode::kRateLimited));
  CHECK(client::is_retryable(ErrorCode::kInternalError));
  CHECK(!client::is_retryable(ErrorCode::kInvalidMessage));
  CHECK(!client::is_retryable(ErrorCode::kUnsupportedVersion));
  CHECK(!client::is_retryable(ErrorCode::kInvalidInput));
  CHECK(!client::is_retryable(ErrorCode::kDuplicateRequest));
  CHECK(!client::is_retryable(ErrorCode::kRequestNotFound));
}

}  // namespace

int main() {
  test_encode_user_message();
  test_encode_cancel();
  test_text_limits_and_frame_size();
  test_trim_whitespace();
  test_invalid_utf8();
  test_invalid_ids();
  test_decode_text_delta();
  test_emotion_fallback();
  test_decode_done();
  test_decode_error();
  test_decode_rejects();
  test_frame_limit();
  test_helper_mappings();

  if (g_failures != 0) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "protocol tests passed\n";
  return 0;
}
