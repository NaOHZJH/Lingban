#include <cstddef>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "desktop_pet/client/controller.hpp"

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

std::string MakeFrame(std::string_view session_id, std::string_view request_id,
                      std::string_view type, std::string_view payload) {
  return "{\"protocol_version\":\"0.1\",\"session_id\":\"" +
         std::string(session_id) + "\",\"request_id\":\"" +
         std::string(request_id) + "\",\"type\":\"" + std::string(type) +
         "\",\"payload\":" + std::string(payload) + "}";
}

std::string ErrorFrame(std::string_view session_json,
                       std::string_view request_json,
                       std::string_view payload) {
  return "{\"protocol_version\":\"0.1\",\"session_id\":" +
         std::string(session_json) + ",\"request_id\":" +
         std::string(request_json) + ",\"type\":\"error\",\"payload\":" +
         std::string(payload) + "}";
}

client::BackendEvent ConnectedEvent() {
  client::BackendEvent event;
  event.type = client::BackendEvent::Type::kConnected;
  return event;
}

client::BackendEvent TextEvent(std::string raw) {
  client::BackendEvent event;
  event.type = client::BackendEvent::Type::kText;
  event.text = std::move(raw);
  return event;
}

client::BackendEvent DisconnectedEvent() {
  client::BackendEvent event;
  event.type = client::BackendEvent::Type::kDisconnected;
  event.reason = client::BackendEvent::DisconnectReason::kReadFailed;
  event.detail = "test disconnect";
  return event;
}

struct FakeTransport {
  std::vector<std::string> sent;
  int closes = 0;

  client::ControllerTransport AsTransport() {
    client::ControllerTransport transport;
    transport.send = [this](std::string frame) {
      sent.push_back(std::move(frame));
    };
    transport.close = [this] { ++closes; };
    return transport;
  }
};

std::vector<client::ControllerEvent> Drain(
    client::ConversationController& controller) {
  std::vector<client::ControllerEvent> events;
  client::ControllerEvent event;
  while (controller.TryPopEvent(event)) {
    events.push_back(std::move(event));
  }
  return events;
}

// Encoded ids, types and text are plain UTF-8, so a quote scan is enough here
// and keeps the tests independent of any JSON library.
std::string JsonStringField(std::string_view raw, std::string_view key) {
  const std::string needle = "\"" + std::string(key) + "\":\"";
  const auto pos = raw.find(needle);
  if (pos == std::string_view::npos) {
    ++g_failures;
    return {};
  }
  const auto start = pos + needle.size();
  const auto end = raw.find('"', start);
  if (end == std::string_view::npos) {
    ++g_failures;
    return {};
  }
  return std::string(raw.substr(start, end - start));
}

struct RequestIds {
  std::string session;
  std::string request;
};

RequestIds SentIds(const std::string& raw) {
  return {JsonStringField(raw, "session_id"),
          JsonStringField(raw, "request_id")};
}

bool HasEvent(const std::vector<client::ControllerEvent>& events,
              client::ControllerEvent::Type type) {
  for (const auto& event : events) {
    if (event.type == type) {
      return true;
    }
  }
  return false;
}

const client::ControllerEvent* FindEvent(
    const std::vector<client::ControllerEvent>& events,
    client::ControllerEvent::Type type) {
  for (const auto& event : events) {
    if (event.type == type) {
      return &event;
    }
  }
  return nullptr;
}

std::vector<std::string> DeltaTexts(
    const std::vector<client::ControllerEvent>& events) {
  std::vector<std::string> texts;
  for (const auto& event : events) {
    if (event.type == client::ControllerEvent::Type::kTextDelta) {
      texts.push_back(event.text);
    }
  }
  return texts;
}

void test_completed_request() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  CHECK(HasEvent(Drain(controller), client::ControllerEvent::Type::kConnected));

  CHECK(controller.SendText("  你好  "));
  CHECK(fake.sent.size() == 1);
  CHECK(JsonStringField(fake.sent[0], "type") == "user_message");
  CHECK(JsonStringField(fake.sent[0], "text") == "你好");
  const auto ids = SentIds(fake.sent[0]);
  CHECK(ids.session == controller.session_id());
  CHECK(ids.request.rfind("req_", 0) == 0);

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":0,"text":"你"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":2,"text":"c"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":1,"text":"b"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":1,"text":"b"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "emotion", R"({"value":"happy"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"completed"})")));

  const auto events = Drain(controller);
  const auto texts = DeltaTexts(events);
  CHECK(texts.size() == 3);
  CHECK(texts.size() == 3 && texts[0] == "你");
  CHECK(texts.size() == 3 && texts[1] == "b");
  CHECK(texts.size() == 3 && texts[2] == "c");
  const auto* emotion = FindEvent(events, client::ControllerEvent::Type::kEmotion);
  CHECK(emotion != nullptr && emotion->emotion == client::Emotion::kHappy);
  const auto* done = FindEvent(events, client::ControllerEvent::Type::kDone);
  CHECK(done != nullptr && done->done_status == client::DoneStatus::kCompleted);
  CHECK(!controller.has_active_request());

  const std::string first_request = ids.request;
  CHECK(controller.SendText("next"));
  const auto next_ids = SentIds(fake.sent.back());
  CHECK(next_ids.request != first_request);
}

void test_cancel_filters_fragments() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);

  CHECK(controller.SendText("hello"));
  const auto ids = SentIds(fake.sent.back());
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":0,"text":"a"})")));
  const auto before = Drain(controller);
  CHECK(DeltaTexts(before).size() == 1);

  CHECK(controller.CancelActive());
  CHECK(fake.sent.size() == 2);
  CHECK(JsonStringField(fake.sent[1], "type") == "cancel");
  CHECK(JsonStringField(fake.sent[1], "session_id") == ids.session);
  CHECK(JsonStringField(fake.sent[1], "request_id") == ids.request);
  CHECK(!controller.CancelActive());
  CHECK(fake.sent.size() == 2);

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":1,"text":"late"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "emotion", R"({"value":"sad"})")));
  const auto ignored = Drain(controller);
  CHECK(!HasEvent(ignored, client::ControllerEvent::Type::kTextDelta));
  CHECK(!HasEvent(ignored, client::ControllerEvent::Type::kEmotion));

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"cancelled"})")));
  const auto terminal = Drain(controller);
  const auto* done = FindEvent(terminal, client::ControllerEvent::Type::kDone);
  CHECK(done != nullptr && done->done_status == client::DoneStatus::kCancelled);
  CHECK(!controller.has_active_request());
}

void test_cancel_completed_race_is_accepted() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("race"));
  const auto ids = SentIds(fake.sent.back());
  CHECK(controller.CancelActive());

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"completed"})")));
  const auto terminal = Drain(controller);
  const auto* done = FindEvent(terminal, client::ControllerEvent::Type::kDone);
  CHECK(done != nullptr && done->done_status == client::DoneStatus::kCompleted);
  CHECK(!controller.has_active_request());
}

void test_duplicate_message_error_keeps_request() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("dup"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent(ErrorFrame(
      "\"" + ids.session + "\"", "\"" + ids.request + "\"",
      R"({"code":"DUPLICATE_REQUEST","message":"dup","retryable":false,"scope":"message"})")));
  const auto errors = Drain(controller);
  const auto* error = FindEvent(errors, client::ControllerEvent::Type::kError);
  CHECK(error != nullptr && error->error_scope == client::ErrorScope::kMessage);
  CHECK(error != nullptr && error->error_code == client::ErrorCode::kDuplicateRequest);
  CHECK(error != nullptr && error->keeps_active_request);
  CHECK(controller.has_active_request());

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":0,"text":"ok"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"completed"})")));
  const auto events = Drain(controller);
  CHECK(DeltaTexts(events).size() == 1);
  CHECK(HasEvent(events, client::ControllerEvent::Type::kDone));
  CHECK(!controller.has_active_request());
}

void test_message_error_rejects_active_request() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("busy"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent(ErrorFrame(
      "\"" + ids.session + "\"", "\"" + ids.request + "\"",
      R"({"code":"SESSION_BUSY","message":"busy","retryable":true,"scope":"message"})")));
  const auto events = Drain(controller);
  const auto* error = FindEvent(events, client::ControllerEvent::Type::kError);
  CHECK(error != nullptr && error->retryable);
  CHECK(error != nullptr && !error->keeps_active_request);
  CHECK(!controller.has_active_request());

  const std::size_t sent_before = fake.sent.size();
  CHECK(controller.SendText("next"));
  CHECK(fake.sent.size() == sent_before + 1);
}

void test_request_error_terminates_without_done() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("timeout"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent(ErrorFrame(
      "\"" + ids.session + "\"", "\"" + ids.request + "\"",
      R"({"code":"MODEL_TIMEOUT","message":"timeout","retryable":true,"scope":"request"})")));
  const auto events = Drain(controller);
  const auto* error = FindEvent(events, client::ControllerEvent::Type::kError);
  CHECK(error != nullptr && error->error_scope == client::ErrorScope::kRequest);
  CHECK(error != nullptr && !error->keeps_active_request);
  CHECK(!HasEvent(events, client::ControllerEvent::Type::kDone));
  CHECK(!controller.has_active_request());
  CHECK(controller.SendText("retry manually"));
}

void test_message_error_for_other_request_keeps_active() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("active"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent(ErrorFrame(
      "null", "null",
      R"({"code":"INVALID_MESSAGE","message":"bad cancel","retryable":false,"scope":"message"})")));
  controller.HandleBackendEvent(TextEvent(ErrorFrame(
      "\"" + ids.session + "\"", "\"req_other\"",
      R"({"code":"REQUEST_NOT_FOUND","message":"missing","retryable":false,"scope":"message"})")));
  const auto errors = Drain(controller);
  CHECK(HasEvent(errors, client::ControllerEvent::Type::kError));
  CHECK(controller.has_active_request());

  // A late request-scope terminal for another/unknown request is not ours.
  controller.HandleBackendEvent(TextEvent(ErrorFrame(
      "\"" + ids.session + "\"", "\"req_other\"",
      R"({"code":"INTERNAL_ERROR","message":"late","retryable":true,"scope":"request"})")));
  CHECK(!HasEvent(Drain(controller), client::ControllerEvent::Type::kError));
  CHECK(controller.has_active_request());

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"completed"})")));
  CHECK(HasEvent(Drain(controller), client::ControllerEvent::Type::kDone));
  CHECK(!controller.has_active_request());
}

void test_disconnect_ends_wait_and_blocks_send() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("waiting"));
  const auto ids = SentIds(fake.sent.back());

  const std::size_t sent_before = fake.sent.size();
  controller.HandleBackendEvent(DisconnectedEvent());
  const auto events = Drain(controller);
  const auto* disconnected =
      FindEvent(events, client::ControllerEvent::Type::kDisconnected);
  CHECK(disconnected != nullptr);
  CHECK(disconnected != nullptr && disconnected->request_id.has_value() &&
        *disconnected->request_id == ids.request);
  CHECK(!controller.connected());
  CHECK(!controller.has_active_request());
  CHECK(!controller.SendText("too soon"));
  CHECK(fake.sent.size() == sent_before);

  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("reconnected manually"));
}

void test_stale_frames_are_ignored() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(TextEvent(
      MakeFrame("sess_1", "req_1", "text_delta", R"({"seq":0,"text":"x"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame("sess_1", "req_1", "done", R"({"status":"completed"})")));
  CHECK(Drain(controller).empty());

  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("one"));
  const auto ids = SentIds(fake.sent.back());
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"completed"})")));
  (void)Drain(controller);
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":1,"text":"late"})")));
  CHECK(!HasEvent(Drain(controller), client::ControllerEvent::Type::kTextDelta));
}

void test_invalid_server_frame_closes() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("active"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent("{"));
  const auto events = Drain(controller);
  const auto* error = FindEvent(events, client::ControllerEvent::Type::kError);
  CHECK(error != nullptr);
  CHECK(error != nullptr && error->error_code == client::ErrorCode::kInvalidMessage);
  CHECK(fake.closes == 1);
  CHECK(controller.has_active_request());

  controller.HandleBackendEvent(DisconnectedEvent());
  (void)Drain(controller);
  CHECK(!controller.has_active_request());
}

void test_local_invalid_text() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);

  CHECK(!controller.SendText("   "));
  CHECK(fake.sent.empty());
  const auto events = Drain(controller);
  const auto* error = FindEvent(events, client::ControllerEvent::Type::kError);
  CHECK(error != nullptr && error->error_code == client::ErrorCode::kInvalidInput);
  CHECK(!controller.has_active_request());
}

void test_bounded_reorder_cache() {
  FakeTransport fake;
  client::ControllerOptions options;
  options.max_pending_deltas = 2;
  client::ConversationController controller(fake.AsTransport(), options);
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("reorder"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":1,"text":"b"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":2,"text":"c"})")));
  CHECK(controller.buffered_fragments() == 2);

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":0,"text":"a"})")));

  const auto texts = DeltaTexts(Drain(controller));
  CHECK(texts.size() == 3);
  CHECK(texts.size() == 3 && texts[0] == "a");
  CHECK(texts.size() == 3 && texts[1] == "b");
  CHECK(texts.size() == 3 && texts[2] == "c");
  CHECK(controller.buffered_fragments() == 0);
}

void test_reorder_cache_overflow_faults() {
  FakeTransport fake;
  client::ControllerOptions options;
  options.max_pending_deltas = 2;
  client::ConversationController controller(fake.AsTransport(), options);
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("overflow"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":1,"text":"b"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":2,"text":"c"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":3,"text":"d"})")));

  const auto events = Drain(controller);
  const auto* error = FindEvent(events, client::ControllerEvent::Type::kError);
  CHECK(error != nullptr && error->error_code == client::ErrorCode::kInvalidMessage);
  CHECK(!HasEvent(events, client::ControllerEvent::Type::kTextDelta));
  CHECK(fake.closes == 1);
  CHECK(!controller.connected());
  CHECK(!controller.has_active_request());

  // A later terminal must not turn the lossy gap into a successful done.
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"completed"})")));
  CHECK(!HasEvent(Drain(controller), client::ControllerEvent::Type::kDone));
  CHECK(!controller.SendText("after fault"));
}

void test_done_with_gap_faults() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("gap"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":0,"text":"a"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":2,"text":"c"})")));
  CHECK(controller.buffered_fragments() == 1);
  (void)Drain(controller);

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"completed"})")));
  const auto events = Drain(controller);
  const auto* error = FindEvent(events, client::ControllerEvent::Type::kError);
  CHECK(error != nullptr && error->error_code == client::ErrorCode::kInvalidMessage);
  CHECK(!HasEvent(events, client::ControllerEvent::Type::kTextDelta));
  CHECK(!HasEvent(events, client::ControllerEvent::Type::kDone));
  CHECK(fake.closes == 1);
  CHECK(!controller.has_active_request());
}

void test_request_error_does_not_flush_gap() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("gap-error"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":0,"text":"a"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":2,"text":"c"})")));
  (void)Drain(controller);

  controller.HandleBackendEvent(TextEvent(ErrorFrame(
      "\"" + ids.session + "\"", "\"" + ids.request + "\"",
      R"({"code":"MODEL_TIMEOUT","message":"timeout","retryable":true,"scope":"request"})")));
  const auto events = Drain(controller);
  CHECK(HasEvent(events, client::ControllerEvent::Type::kError));
  CHECK(!HasEvent(events, client::ControllerEvent::Type::kTextDelta));
  CHECK(!HasEvent(events, client::ControllerEvent::Type::kDone));
  CHECK(!controller.has_active_request());
}

void test_cancel_rejected_keeps_request_running() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("keep going"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":0,"text":"a"})")));
  CHECK(controller.CancelActive());
  // A fragment produced while the cancel is pending is filtered but keeps the
  // sequence bookkeeping coherent.
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":1,"text":"hidden"})")));
  (void)Drain(controller);

  controller.HandleBackendEvent(TextEvent(ErrorFrame(
      "\"" + ids.session + "\"", "\"" + ids.request + "\"",
      R"({"code":"REQUEST_NOT_FOUND","message":"cancel rejected","retryable":false,"scope":"message"})")));
  const auto errors = Drain(controller);
  CHECK(HasEvent(errors, client::ControllerEvent::Type::kError));
  CHECK(!HasEvent(errors, client::ControllerEvent::Type::kTextDelta));
  CHECK(controller.has_active_request());

  // Stop remains in effect even when cancellation is rejected.
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":5,"text":"b"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"completed"})")));
  const auto events = Drain(controller);
  const auto texts = DeltaTexts(events);
  CHECK(texts.empty());
  CHECK(HasEvent(events, client::ControllerEvent::Type::kDone));
  CHECK(!controller.has_active_request());
}

void test_input_rejected_after_immediate_cancel() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("busy"));
  const auto ids = SentIds(fake.sent.back());
  CHECK(controller.CancelActive());
  controller.HandleBackendEvent(TextEvent(ErrorFrame(
      "\"" + ids.session + "\"", "\"" + ids.request + "\"",
      R"({"code":"SESSION_BUSY","message":"busy","retryable":true,"scope":"message"})")));
  CHECK(!controller.has_active_request());
}

void test_max_seq_does_not_overflow() {
  FakeTransport fake;
  client::ConversationController controller(fake.AsTransport());
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("maxseq"));
  const auto ids = SentIds(fake.sent.back());
  CHECK(controller.CancelActive());

  controller.HandleBackendEvent(TextEvent(MakeFrame(
      ids.session, ids.request, "text_delta",
      R"({"seq":9223372036854775807,"text":"last"})")));
  controller.HandleBackendEvent(TextEvent(ErrorFrame(
      "\"" + ids.session + "\"", "\"" + ids.request + "\"",
      R"({"code":"REQUEST_NOT_FOUND","message":"cancel rejected","retryable":false,"scope":"message"})")));
  (void)Drain(controller);

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"completed"})")));
  CHECK(HasEvent(Drain(controller), client::ControllerEvent::Type::kDone));
  CHECK(!controller.has_active_request());
}

void test_controller_event_queue_overflow_faults() {
  FakeTransport fake;
  client::ControllerOptions options;
  options.event_queue_capacity = 2;
  client::ConversationController controller(fake.AsTransport(), options);
  controller.HandleBackendEvent(ConnectedEvent());
  (void)Drain(controller);
  CHECK(controller.SendText("flood"));
  const auto ids = SentIds(fake.sent.back());

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":0,"text":"a"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":1,"text":"b"})")));
  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "text_delta", R"({"seq":2,"text":"c"})")));

  const auto events = Drain(controller);
  CHECK(events.size() == 1);
  const auto* fault =
      FindEvent(events, client::ControllerEvent::Type::kDisconnected);
  CHECK(fault != nullptr);
  CHECK(fault != nullptr &&
        fault->disconnect_reason ==
            client::BackendEvent::DisconnectReason::kEventQueueOverflow);
  CHECK(!HasEvent(events, client::ControllerEvent::Type::kTextDelta));
  CHECK(fake.closes == 1);
  CHECK(!controller.connected());
  CHECK(!controller.has_active_request());

  controller.HandleBackendEvent(TextEvent(
      MakeFrame(ids.session, ids.request, "done", R"({"status":"completed"})")));
  CHECK(Drain(controller).empty());
}

}  // namespace

int main() {
  test_completed_request();
  test_cancel_filters_fragments();
  test_cancel_completed_race_is_accepted();
  test_duplicate_message_error_keeps_request();
  test_message_error_rejects_active_request();
  test_request_error_terminates_without_done();
  test_message_error_for_other_request_keeps_active();
  test_disconnect_ends_wait_and_blocks_send();
  test_stale_frames_are_ignored();
  test_invalid_server_frame_closes();
  test_local_invalid_text();
  test_bounded_reorder_cache();
  test_reorder_cache_overflow_faults();
  test_done_with_gap_faults();
  test_request_error_does_not_flush_gap();
  test_cancel_rejected_keeps_request_running();
  test_max_seq_does_not_overflow();
  test_input_rejected_after_immediate_cancel();
  test_controller_event_queue_overflow_faults();

  if (g_failures != 0) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "controller tests passed\n";
  return 0;
}
