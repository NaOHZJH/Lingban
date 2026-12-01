// Development-only WebSocket CLI. Not part of the installed client.

#include <cerrno>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "desktop_pet/client/backend_client.hpp"
#include "desktop_pet/client/controller.hpp"

namespace client = desktop_pet::client;

namespace {

struct Args {
  std::string host = "127.0.0.1";
  int port = 0;
  std::string text;
  bool text_set = false;
  std::string session;
  int cancel_after_ms = -1;
  int timeout_ms = 15000;
};

void PrintUsage(std::ostream& out) {
  out << "usage: desktop_pet_ws_cli --port <port> --text <text> "
         "[--host <host>] [--session <id>] [--cancel-after-ms <ms>] "
         "[--timeout-ms <ms>]\n";
}

bool ParseInt(const std::string& text, int& out) {
  if (text.empty()) {
    return false;
  }
  errno = 0;
  char* end = nullptr;
  const long value = std::strtol(text.c_str(), &end, 10);
  if (errno != 0 || end == text.c_str() || *end != '\0' || value < INT_MIN ||
      value > INT_MAX) {
    return false;
  }
  out = static_cast<int>(value);
  return true;
}

bool ParseArgs(const std::vector<std::string>& argv, Args& args,
               std::string& error) {
  for (std::size_t i = 1; i < argv.size(); ++i) {
    const std::string& flag = argv[i];
    const bool has_value = i + 1 < argv.size();
    if (flag == "--host") {
      if (!has_value) {
        error = "--host requires a value";
        return false;
      }
      args.host = argv[++i];
      if (args.host.empty()) {
        error = "--host must not be empty";
        return false;
      }
    } else if (flag == "--port") {
      if (!has_value) {
        error = "--port requires a value";
        return false;
      }
      if (!ParseInt(argv[++i], args.port) || args.port < 1 || args.port > 65535) {
        error = "--port must be an integer in 1..65535";
        return false;
      }
    } else if (flag == "--text") {
      if (!has_value) {
        error = "--text requires a value";
        return false;
      }
      args.text = argv[++i];
      args.text_set = true;
    } else if (flag == "--session") {
      if (!has_value) {
        error = "--session requires a value";
        return false;
      }
      args.session = argv[++i];
    } else if (flag == "--cancel-after-ms") {
      if (!has_value) {
        error = "--cancel-after-ms requires a value";
        return false;
      }
      if (!ParseInt(argv[++i], args.cancel_after_ms) ||
          args.cancel_after_ms < 0) {
        error = "--cancel-after-ms must be a non-negative integer";
        return false;
      }
    } else if (flag == "--timeout-ms") {
      if (!has_value) {
        error = "--timeout-ms requires a value";
        return false;
      }
      if (!ParseInt(argv[++i], args.timeout_ms) || args.timeout_ms <= 0) {
        error = "--timeout-ms must be a positive integer";
        return false;
      }
    } else if (flag == "--help" || flag == "-h") {
      PrintUsage(std::cout);
      std::exit(0);
    } else {
      error = "unknown argument: " + flag;
      return false;
    }
  }

  if (args.port == 0) {
    error = "--port is required";
    return false;
  }
  if (!args.text_set) {
    error = "--text is required";
    return false;
  }
  return true;
}

const char* ReasonText(client::BackendEvent::DisconnectReason reason) {
  using Reason = client::BackendEvent::DisconnectReason;
  switch (reason) {
    case Reason::kNone:
      return "none";
    case Reason::kConnectFailed:
      return "connect failed";
    case Reason::kHandshakeFailed:
      return "handshake failed";
    case Reason::kReadFailed:
      return "read failed";
    case Reason::kWriteFailed:
      return "write failed";
    case Reason::kTimeout:
      return "timeout";
    case Reason::kRemoteClose:
      return "remote close";
    case Reason::kLocalClose:
      return "local close";
    case Reason::kProtocolError:
      return "protocol error";
    case Reason::kEventQueueOverflow:
      return "event queue overflow";
    case Reason::kSendQueueOverflow:
      return "send queue overflow";
    case Reason::kInternalError:
      return "internal error";
  }
  return "unknown";
}

class Printer {
 public:
  void Text(const std::string& text) {
    if (!text.empty()) {
      std::cout << text << std::flush;
      text_open_ = true;
    }
  }

  void Line(const std::string& line) {
    CloseText();
    std::cout << line << '\n';
  }

 private:
  void CloseText() {
    if (text_open_) {
      std::cout << '\n';
      text_open_ = false;
    }
  }

  bool text_open_ = false;
};

void PrintEvent(const client::ControllerEvent& event, Printer& printer) {
  using Type = client::ControllerEvent::Type;
  switch (event.type) {
    case Type::kConnected:
      printer.Line("[connected]");
      return;
    case Type::kDisconnected:
      printer.Line("[disconnected] " + std::string(ReasonText(event.disconnect_reason)) +
                   (event.disconnect_detail.empty()
                        ? std::string()
                        : " (" + event.disconnect_detail + ")"));
      return;
    case Type::kTextDelta:
      printer.Text(event.text);
      return;
    case Type::kEmotion:
      printer.Line("[emotion] " +
                   std::string(client::to_string(event.emotion)));
      return;
    case Type::kDone:
      printer.Line("[done] " +
                   std::string(client::to_string(event.done_status)));
      return;
    case Type::kError:
      printer.Line("[error] " +
                   std::string(client::to_string(event.error_code)) + ": " +
                   event.error_message + " (scope=" +
                   std::string(client::to_string(event.error_scope)) +
                   ", retryable=" + (event.retryable ? "true" : "false") +
                   ")");
      return;
  }
}

int Run(const Args& args) {
  client::BackendOptions backend_options;
  backend_options.host = args.host;
  backend_options.port = std::to_string(args.port);

  client::BackendClient backend(backend_options);
  client::ControllerTransport transport;
  transport.send = [&backend](std::string frame) {
    backend.Send(std::move(frame));
  };
  transport.close = [&backend] { backend.Close(); };

  client::ControllerOptions controller_options;
  controller_options.session_id = args.session;
  client::ConversationController controller(std::move(transport),
                                            std::move(controller_options));

  backend.Start();
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(args.timeout_ms);

  Printer printer;
  bool send_attempted = false;
  bool cancel_sent = false;
  bool finished = false;
  int exit_code = 3;  // timeout without a terminal event
  auto cancel_deadline = std::chrono::steady_clock::time_point::max();

  while (!finished && std::chrono::steady_clock::now() < deadline) {
    client::BackendEvent backend_event;
    while (backend.events().TryPop(backend_event)) {
      controller.HandleBackendEvent(backend_event);
    }

    client::ControllerEvent event;
    while (controller.TryPopEvent(event)) {
      PrintEvent(event, printer);
      using Type = client::ControllerEvent::Type;
      if (event.type == Type::kDone) {
        finished = true;
        exit_code = 0;
      } else if (event.type == Type::kDisconnected) {
        finished = true;
        exit_code = 5;
      } else if (event.type == Type::kError &&
                 !controller.has_active_request()) {
        finished = true;
        exit_code = 4;
      }
    }
    if (finished) {
      break;
    }

    if (!send_attempted && controller.connected()) {
      send_attempted = true;
      if (controller.SendText(args.text)) {
        printer.Line("[send] session_id=" + controller.session_id() +
                     " request_id=" + controller.active_request_id());
        if (args.cancel_after_ms >= 0) {
          cancel_deadline = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(args.cancel_after_ms);
        }
      }
    }

    if (send_attempted && !cancel_sent && args.cancel_after_ms >= 0 &&
        controller.has_active_request() &&
        std::chrono::steady_clock::now() >= cancel_deadline) {
      if (controller.CancelActive()) {
        cancel_sent = true;
        printer.Line("[cancel] sent");
      }
    }

    if (!finished) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  if (!finished) {
    printer.Line("[timeout] no terminal event");
    exit_code = 3;
  }

  backend.Close();
  return exit_code;
}

int RunMain(const std::vector<std::string>& argv) {
  Args args;
  std::string error;
  if (!ParseArgs(argv, args, error)) {
    std::cerr << "error: " << error << '\n';
    PrintUsage(std::cerr);
    return 2;
  }
  return Run(args);
}

}  // namespace

#ifdef _WIN32
namespace {

std::string Utf8FromWide(const wchar_t* text) {
  if (text == nullptr) {
    return {};
  }
  const int size =
      WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1) {
    return {};
  }
  std::string out(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
  out.resize(static_cast<std::size_t>(size - 1));
  return out;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(CP_UTF8);
  SetConsoleCP(CP_UTF8);
  std::vector<std::string> args;
  args.reserve(static_cast<std::size_t>(argc));
  for (int i = 0; i < argc; ++i) {
    args.push_back(Utf8FromWide(argv[i]));
  }
  return RunMain(args);
}
#else
int main(int argc, char** argv) {
  std::vector<std::string> args;
  args.reserve(static_cast<std::size_t>(argc));
  for (int i = 0; i < argc; ++i) {
    args.emplace_back(argv[i] == nullptr ? "" : argv[i]);
  }
  return RunMain(args);
}
#endif
