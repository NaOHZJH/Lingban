#include "desktop_pet/client/backend_client.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "desktop_pet/client/protocol.hpp"

namespace desktop_pet::client {

namespace {

// A single frame write is bounded so a stalled peer surfaces as kWriteFailed
// instead of parking the network thread forever.
constexpr int kSendTimeoutMs = 30000;

std::wstring WideFromUtf8(std::string_view text) {
  if (text.empty()) {
    return {};
  }
  const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                       static_cast<int>(text.size()), nullptr, 0);
  if (size <= 0) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), size);
  return out;
}

std::string Utf8FromWide(const wchar_t* text, int length) {
  if (text == nullptr || length <= 0) {
    return {};
  }
  const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0,
                                       nullptr, nullptr);
  if (size <= 0) {
    return {};
  }
  std::string out(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, length, out.data(), size, nullptr, nullptr);
  return out;
}

// WinHTTP error codes live in winhttp.dll's message table, not the system one.
std::string WinErrorText(DWORD code) {
  const HMODULE winhttp = GetModuleHandleW(L"winhttp.dll");
  wchar_t* buffer = nullptr;
  DWORD length = 0;
  if (winhttp != nullptr) {
    length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER |
                                FORMAT_MESSAGE_FROM_HMODULE |
                                FORMAT_MESSAGE_IGNORE_INSERTS,
                            winhttp, code, 0,
                            reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
  }
  if (length == 0) {
    length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER |
                                FORMAT_MESSAGE_FROM_SYSTEM |
                                FORMAT_MESSAGE_IGNORE_INSERTS,
                            nullptr, code, 0,
                            reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
  }
  std::string text;
  if (length != 0 && buffer != nullptr) {
    text = Utf8FromWide(buffer, static_cast<int>(length));
    LocalFree(buffer);
  }
  while (!text.empty() && (text.back() == '\r' || text.back() == '\n' ||
                           text.back() == ' ')) {
    text.pop_back();
  }
  if (text.empty()) {
    text = "Win32 error " + std::to_string(code);
  } else {
    text += " (Win32 error " + std::to_string(code) + ")";
  }
  return text;
}

// WinHttpSetTimeouts takes int milliseconds; 0 and -1 mean "no time-out".
int Milliseconds(std::chrono::milliseconds value) {
  if (value.count() <= 0) {
    return -1;
  }
  return static_cast<int>(
      std::min<std::int64_t>(value.count(), std::numeric_limits<int>::max()));
}

// RAII owner for a WinHTTP handle.
struct WinHttpHandle {
  WinHttpHandle() = default;
  explicit WinHttpHandle(HINTERNET handle) : value(handle) {}
  ~WinHttpHandle() { Reset(); }

  WinHttpHandle(const WinHttpHandle&) = delete;
  WinHttpHandle& operator=(const WinHttpHandle&) = delete;

  WinHttpHandle(WinHttpHandle&& other) noexcept : value(other.value) {
    other.value = nullptr;
  }

  WinHttpHandle& operator=(WinHttpHandle&& other) noexcept {
    if (this != &other) {
      Reset();
      value = other.value;
      other.value = nullptr;
    }
    return *this;
  }

  void Reset() {
    if (value != nullptr) {
      WinHttpCloseHandle(value);
      value = nullptr;
    }
  }

  explicit operator bool() const noexcept { return value != nullptr; }

  HINTERNET value = nullptr;
};

}  // namespace

// One command thread owns connect/handshake/sends/close; one receive thread
// blocks in WinHttpWebSocketReceive. WinHTTP exposes the send and receive
// channels separately, so exactly one writer and one reader touch the socket.
// Handles are freed only after both threads have exited.
struct BackendClient::State : std::enable_shared_from_this<BackendClient::State> {
  State(BackendOptions options_in, std::shared_ptr<EventQueue<BackendEvent>> queue)
      : options(std::move(options_in)), events(std::move(queue)) {}

  ~State() { Shutdown(); }

  struct Command {
    enum class Type {
      kText,
      kClose,
    };

    Type type = Type::kText;
    std::string frame;  // kText
    BackendEvent::DisconnectReason reason =
        BackendEvent::DisconnectReason::kLocalClose;  // kClose
    std::string detail;
    USHORT code = WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS;
  };

  void StartThreads() {
    active_threads_.fetch_add(1);
    try {
      worker_ = std::thread([self = shared_from_this()] { self->WorkerMain(); });
    } catch (...) {
      active_threads_.fetch_sub(1);
      throw;
    }
  }

  bool IsNetworkThread() const noexcept {
    const DWORD id = GetCurrentThreadId();
    return id == worker_tid_.load() || id == reader_tid_.load();
  }

  // Bounded shutdown requested by the owner; both threads are then joined.
  void Shutdown() {
    if (shutdown_started_.exchange(true)) {
      return;
    }
    if (active_threads_.load() != 0) {
      RequestClose(BackendEvent::DisconnectReason::kLocalClose, "client destroyed",
                   WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS);
      WaitStopped(options.close_timeout + std::chrono::milliseconds(500));
      if (active_threads_.load() != 0) {
        AbortClose(WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS);
      }
      if (!WaitStopped(std::chrono::milliseconds(500))) {
        // A peer that never answers must not hang the owner's thread.
        std::lock_guard<std::mutex> lock(thread_mutex_);
        DetachThread(worker_);
        DetachThread(reader_);
        return;
      }
    }
    // A joinable std::thread must never reach its destructor, so always join.
    JoinOrDetach(worker_);
    JoinOrDetach(reader_);
  }

  // Destruction from a network callback cannot join its own thread.
  void DetachSelf() {
    shutdown_started_.store(true);
    stopped_.store(true);
    closing_.store(true);
    command_cv_.notify_all();
    DetachThread(worker_);
    DetachThread(reader_);
  }

  void WorkerMain() {
    worker_tid_.store(GetCurrentThreadId());
    try {
      RunWorker();
    } catch (...) {
      Finish(BackendEvent::DisconnectReason::kInternalError,
             "network thread exception");
      AbortClose(WINHTTP_WEB_SOCKET_SERVER_ERROR_CLOSE_STATUS);
    }
    HandleThreadExit();
  }

  void ReaderMain() {
    reader_tid_.store(GetCurrentThreadId());
    try {
      ReceiveLoop();
    } catch (...) {
      Finish(BackendEvent::DisconnectReason::kInternalError,
             "receive thread exception");
      AbortClose(WINHTTP_WEB_SOCKET_SERVER_ERROR_CLOSE_STATUS);
    }
    HandleThreadExit();
  }

  void RunWorker() {
    if (!ConnectAndUpgrade()) {
      return;
    }
    connected_.store(true);
    EmitConnected();
    if (!StartReader()) {
      Finish(BackendEvent::DisconnectReason::kInternalError,
             "cannot start the receive thread");
      return;
    }
    CommandLoop();
  }

  bool StartReader() {
    std::lock_guard<std::mutex> lock(thread_mutex_);
    if (shutdown_started_.load()) { return false; }
    active_threads_.fetch_add(1);
    try {
      reader_ = std::thread([self = shared_from_this()] { self->ReaderMain(); });
    } catch (...) {
      active_threads_.fetch_sub(1);
      return false;
    }
    return true;
  }

  // Frees the handles only once neither thread can touch them any more.
  void HandleThreadExit() {
    if (active_threads_.fetch_sub(1) == 1) {
      std::lock_guard<std::mutex> lock(ws_mutex_);
      request_.Reset();
      connect_.Reset();
      ws_.Reset();
      session_.Reset();
    }
    NotifyStopped();
  }

  bool Fail(BackendEvent::DisconnectReason reason, std::string detail) {
    Finish(reason, std::move(detail));
    return false;
  }

  // WinHttpSendRequest/WinHttpReceiveResponse report a deadline as a generic
  // failure; the phase tells which timeout expired.
  bool FailWinHttpStep(BackendEvent::DisconnectReason reason,
                       const char* timeout_detail, const char* label) {
    const DWORD code = GetLastError();
    if (code == ERROR_WINHTTP_TIMEOUT) {
      return Fail(BackendEvent::DisconnectReason::kTimeout, timeout_detail);
    }
    return Fail(reason, std::string(label) + ": " + WinErrorText(code));
  }

  // Runs on the command thread only: the receive thread does not exist yet.
  bool ConnectAndUpgrade() {
    using Reason = BackendEvent::DisconnectReason;
    // The backend runs on this machine, never route it through a proxy.
    session_ = WinHttpHandle(WinHttpOpen(
        L"DesktopPetClient/0.1", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session_) {
      return Fail(Reason::kConnectFailed,
                  "WinHttpOpen failed: " + WinErrorText(GetLastError()));
    }

    const int connect_ms = Milliseconds(options.connect_timeout);
    const int handshake_ms = Milliseconds(options.handshake_timeout);
    WinHttpSetTimeouts(session_.value, connect_ms, connect_ms, handshake_ms,
                       handshake_ms);

    const unsigned long port = std::strtoul(options.port.c_str(), nullptr, 10);
    if (options.port.empty() || port == 0 || port > 65535) {
      return Fail(Reason::kConnectFailed, "invalid port: " + options.port);
    }
    const std::wstring host = WideFromUtf8(options.host);
    if (host.empty()) {
      return Fail(Reason::kConnectFailed, "invalid host: " + options.host);
    }
    connect_ = WinHttpHandle(WinHttpConnect(session_.value, host.c_str(),
                                            static_cast<INTERNET_PORT>(port), 0));
    if (!connect_) {
      return Fail(Reason::kConnectFailed,
                  "WinHttpConnect failed: " + WinErrorText(GetLastError()));
    }

    const std::wstring target = WideFromUtf8(options.target);
    if (target.empty() || target.front() != L'/') {
      return Fail(Reason::kHandshakeFailed,
                  "target must start with '/': " + options.target);
    }
    request_ = WinHttpHandle(WinHttpOpenRequest(
        connect_.value, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    if (!request_) {
      return Fail(Reason::kHandshakeFailed,
                  "WinHttpOpenRequest failed: " + WinErrorText(GetLastError()));
    }

    // Documented buffer type for this option is N/A: no value, no length.
    if (!WinHttpSetOption(request_.value, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET,
                          nullptr, 0)) {
      return Fail(Reason::kHandshakeFailed,
                  "cannot mark the request as a WebSocket upgrade: " +
                      WinErrorText(GetLastError()));
    }
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(request_.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable,
                     sizeof(disable));

    if (!WinHttpSendRequest(request_.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
      return FailWinHttpStep(Reason::kConnectFailed, "connect timeout",
                             "connect failed");
    }
    if (!WinHttpReceiveResponse(request_.value, nullptr)) {
      return FailWinHttpStep(Reason::kHandshakeFailed, "handshake timeout",
                             "handshake failed");
    }

    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request_.value,
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                             WINHTTP_NO_HEADER_INDEX)) {
      return Fail(Reason::kHandshakeFailed,
                  "cannot read the HTTP status: " + WinErrorText(GetLastError()));
    }
    if (status != 101) {
      return Fail(Reason::kHandshakeFailed,
                  "server rejected the WebSocket upgrade with HTTP " +
                      std::to_string(status));
    }

    {
      std::lock_guard<std::mutex> lock(ws_mutex_);
      ws_ = WinHttpHandle(WinHttpWebSocketCompleteUpgrade(request_.value, 0));
    }
    if (!ws_) {
      return Fail(Reason::kHandshakeFailed,
                  "WebSocket upgrade failed: " + WinErrorText(GetLastError()));
    }
    request_.Reset();

    // After the upgrade the receive side must not time out, otherwise an idle
    // session would be dropped; writes keep the bounded send timeout.
    WinHttpSetTimeouts(session_.value, 0, connect_ms, kSendTimeoutMs, 0);
    DWORD close_ms =
        static_cast<DWORD>(std::max<std::int64_t>(1, options.close_timeout.count()));
    WinHttpSetOption(ws_.value, WINHTTP_OPTION_WEB_SOCKET_CLOSE_TIMEOUT, &close_ms,
                     sizeof(close_ms));
    return true;
  }

  HINTERNET CurrentWs() {
    std::lock_guard<std::mutex> lock(ws_mutex_);
    return ws_.value;
  }

  // Only the first caller sends a close frame; later ones just report.
  HINTERNET BeginClose() {
    std::lock_guard<std::mutex> lock(ws_mutex_);
    if (close_sent_ || ws_.value == nullptr) {
      return nullptr;
    }
    close_sent_ = true;
    return ws_.value;
  }

  void AbortClose(USHORT code) {
    const HINTERNET handle = BeginClose();
    if (handle != nullptr) {
      WinHttpWebSocketClose(handle, code, nullptr, 0);
    }
  }

  void CommandLoop() {
    for (;;) {
      Command command;
      {
        std::unique_lock<std::mutex> lock(command_mutex_);
        command_cv_.wait(lock,
                         [this] { return !commands_.empty() || stopped_.load(); });
        if (stopped_.load()) {
          return;
        }
        command = std::move(commands_.front());
        commands_.pop_front();
      }
      if (command.type == Command::Type::kClose) {
        PerformClose(command);
        return;
      }
      SendText(std::move(command.frame));
      if (stopped_.load()) {
        return;
      }
    }
  }

  // Single writer: this runs on the command thread only.
  void SendText(std::string frame) {
    const std::size_t bytes = frame.size();
    const HINTERNET handle = CurrentWs();
    if (handle == nullptr) {
      ReleaseSend(bytes);
      return;
    }
    const DWORD result =
        WinHttpWebSocketSend(handle, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                             frame.data(), static_cast<DWORD>(bytes));
    ReleaseSend(bytes);
    if (result != NO_ERROR) {
      Finish(BackendEvent::DisconnectReason::kWriteFailed,
             "WebSocket send failed: " + WinErrorText(result));
      AbortClose(WINHTTP_WEB_SOCKET_SERVER_ERROR_CLOSE_STATUS);
    }
  }

  void PerformClose(const Command& command) {
    const HINTERNET handle = BeginClose();
    if (handle == nullptr) {
      Finish(command.reason, command.detail);
      return;
    }
    const DWORD result = WinHttpWebSocketClose(handle, command.code, nullptr, 0);
    if (result == NO_ERROR) {
      Finish(command.reason, command.detail);
    } else if (result == ERROR_WINHTTP_TIMEOUT) {
      Finish(BackendEvent::DisconnectReason::kTimeout, "close timeout");
    } else {
      Finish(command.reason, command.detail + ": " + WinErrorText(result));
    }
  }

  void ReceiveLoop() {
    std::string message;
    char buffer[16 * 1024];
    for (;;) {
      const HINTERNET handle = CurrentWs();
      if (handle == nullptr) {
        return;
      }
      DWORD read = 0;
      WINHTTP_WEB_SOCKET_BUFFER_TYPE type = WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE;
      const DWORD result = WinHttpWebSocketReceive(
          handle, buffer, static_cast<DWORD>(sizeof(buffer)), &read, &type);
      if (result != NO_ERROR) {
        HandleReceiveError(result);
        return;
      }
      switch (type) {
        case WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE:
        case WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE:
          message.append(buffer, read);
          if (message.size() > kMaxFrameBytes) {
            ProtocolClose(WINHTTP_WEB_SOCKET_MESSAGE_TOO_BIG_CLOSE_STATUS,
                          "frame exceeds 64 KiB");
            return;
          }
          if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
            std::string text;
            text.swap(message);
            EmitText(std::move(text));
          }
          break;
        case WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE:
        case WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE:
          ProtocolClose(WINHTTP_WEB_SOCKET_INVALID_DATA_TYPE_CLOSE_STATUS,
                        "only text frames are supported");
          return;
        case WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE:
          HandleRemoteClose();
          return;
        default:
          ProtocolClose(WINHTTP_WEB_SOCKET_PROTOCOL_ERROR_CLOSE_STATUS,
                        "unexpected WebSocket buffer type");
          return;
      }
      if (stopped_.load()) {
        return;
      }
    }
  }

  void HandleReceiveError(DWORD code) {
    // A local close cancels the pending receive; the close path reports it.
    if (code == ERROR_WINHTTP_OPERATION_CANCELLED) {
      return;
    }
    if (code == ERROR_WINHTTP_INVALID_SERVER_RESPONSE) {
      ProtocolClose(WINHTTP_WEB_SOCKET_PROTOCOL_ERROR_CLOSE_STATUS,
                    "invalid WebSocket data from the server");
      return;
    }
    Finish(BackendEvent::DisconnectReason::kReadFailed,
           "WebSocket receive failed: " + WinErrorText(code));
    AbortClose(WINHTTP_WEB_SOCKET_SERVER_ERROR_CLOSE_STATUS);
  }

  void HandleRemoteClose() {
    USHORT status = 0;
    char reason[124] = {};
    DWORD consumed = 0;
    std::string detail = "server closed the WebSocket";
    if (WinHttpWebSocketQueryCloseStatus(CurrentWs(), &status, reason,
                                         sizeof(reason), &consumed) == NO_ERROR) {
      detail += " (code=" + std::to_string(status) + ")";
    }
    // Reply with a normal close so the peer can finish its half too.
    AbortClose(WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS);
    Finish(BackendEvent::DisconnectReason::kRemoteClose, std::move(detail));
  }

  void ProtocolClose(USHORT code, std::string detail) {
    AbortClose(code);
    Finish(BackendEvent::DisconnectReason::kProtocolError, std::move(detail));
  }

  void EmitConnected() {
    BackendEvent event;
    event.type = BackendEvent::Type::kConnected;
    event.generation = 1;
    events->Push(std::move(event), true);
  }

  // A raw-frame backlog becomes a disconnect instead of silently losing a
  // done/error frame, so waiters still receive a terminal event.
  void EmitText(std::string text) {
    BackendEvent event;
    event.type = BackendEvent::Type::kText;
    event.generation = 1;
    event.text = std::move(text);
    const std::size_t before = events->dropped();
    events->Push(std::move(event), false);
    if (!stopped_.load() && events->dropped() != before) {
      Finish(BackendEvent::DisconnectReason::kEventQueueOverflow,
             "consumer event queue overflow");
    }
  }

  void ReportDisconnected(BackendEvent::DisconnectReason reason,
                          std::string detail) {
    if (disconnected_reported_.exchange(true)) {
      return;
    }
    BackendEvent event;
    event.type = BackendEvent::Type::kDisconnected;
    event.generation = 1;
    event.reason = reason;
    event.detail = std::move(detail);
    events->Push(std::move(event), true);
  }

  // Locking closes the predicate-check/wait race with Shutdown().
  void NotifyStopped() {
    {
      std::lock_guard<std::mutex> lock(wait_mutex_);
    }
    wait_cv_.notify_all();
  }

  bool WaitStopped(std::chrono::milliseconds timeout) {
    if (active_threads_.load() == 0) {
      return true;
    }
    std::unique_lock<std::mutex> lock(wait_mutex_);
    return wait_cv_.wait_for(lock, timeout, [this] { return active_threads_.load() == 0; });
  }

  void Finish(BackendEvent::DisconnectReason reason, std::string detail) {
    const bool first = !stopped_.exchange(true);
    connected_.store(false);
    closing_.store(true);
    DrainCommands();
    command_cv_.notify_all();
    if (first) {
      ReportDisconnected(reason, std::move(detail));
    }
    NotifyStopped();
  }

  // Frames still queued never reach the wire, so their send budget is returned
  // here to keep the accounting honest.
  void DrainCommands() {
    std::deque<Command> pending;
    {
      std::lock_guard<std::mutex> lock(command_mutex_);
      commands_closed_ = true;
      pending.swap(commands_);
    }
    for (const auto& command : pending) {
      if (command.type == Command::Type::kText) {
        ReleaseSend(command.frame.size());
      }
    }
  }

  // Reserves one sent frame against the bounded send budget. Called on the
  // caller thread so queued-but-not-yet-sent frames are counted too.
  bool TryReserveSend(std::size_t bytes) {
    const std::size_t count = pending_sends_.fetch_add(1) + 1;
    const std::size_t total = pending_send_bytes_.fetch_add(bytes) + bytes;
    const bool ok =
        (options.max_pending_sends == 0 || count <= options.max_pending_sends) &&
        (options.max_pending_send_bytes == 0 ||
         total <= options.max_pending_send_bytes);
    if (!ok) {
      pending_sends_.fetch_sub(1);
      pending_send_bytes_.fetch_sub(bytes);
    }
    return ok;
  }

  void ReleaseSend(std::size_t bytes) {
    pending_sends_.fetch_sub(1);
    pending_send_bytes_.fetch_sub(bytes);
  }

  bool EnqueueCommand(Command command) {
    {
      std::lock_guard<std::mutex> lock(command_mutex_);
      if (commands_closed_ || stopped_.load()) {
        return false;
      }
      commands_.push_back(std::move(command));
    }
    command_cv_.notify_one();
    return true;
  }

  // Frames submitted while disconnected or closing are dropped; the resulting
  // disconnect event ends waiters.
  void SubmitText(std::string frame) {
    if (stopped_.load() || closing_.load() || !connected_.load()) {
      return;
    }
    const std::size_t bytes = frame.size();
    if (!TryReserveSend(bytes)) {
      if (!overflow_reported_.exchange(true)) {
        Finish(BackendEvent::DisconnectReason::kSendQueueOverflow,
               "send queue exceeds its count or byte limit");
      }
      return;
    }
    Command command;
    command.type = Command::Type::kText;
    command.frame = std::move(frame);
    if (!EnqueueCommand(std::move(command))) {
      ReleaseSend(bytes);
    }
  }

  void RequestClose(BackendEvent::DisconnectReason reason, std::string detail,
                    USHORT code) {
    if (stopped_.load() || closing_.exchange(true)) {
      return;
    }
    connected_.store(false);
    Command command;
    command.type = Command::Type::kClose;
    command.reason = reason;
    command.detail = detail;
    command.code = code;
    if (EnqueueCommand(std::move(command))) {
      return;
    }
    AbortClose(code);
    Finish(reason, std::move(detail));
  }

  static void DetachThread(std::thread& thread) {
    if (thread.joinable()) {
      thread.detach();
    }
  }

  static void JoinOrDetach(std::thread& thread) {
    if (!thread.joinable()) {
      return;
    }
    if (thread.get_id() == std::this_thread::get_id()) {
      thread.detach();
      return;
    }
    thread.join();
  }

  BackendOptions options;
  std::shared_ptr<EventQueue<BackendEvent>> events;

  WinHttpHandle session_;
  WinHttpHandle connect_;
  WinHttpHandle request_;
  WinHttpHandle ws_;

  std::mutex ws_mutex_;  // ws_ handle reads, close ownership, handle release
  bool close_sent_ = false;

  std::mutex command_mutex_;
  std::condition_variable command_cv_;
  std::deque<Command> commands_;
  bool commands_closed_ = false;

  std::atomic<std::size_t> pending_sends_{0};
  std::atomic<std::size_t> pending_send_bytes_{0};
  std::atomic<bool> overflow_reported_{false};
  std::atomic<bool> disconnected_reported_{false};

  std::atomic<bool> stopped_{false};
  std::atomic<bool> closing_{false};
  std::atomic<bool> connected_{false};
  std::atomic<bool> shutdown_started_{false};
  std::atomic<int> active_threads_{0};
  std::atomic<DWORD> worker_tid_{0};
  std::atomic<DWORD> reader_tid_{0};

  std::mutex thread_mutex_;
  std::thread worker_;
  std::thread reader_;

  std::mutex wait_mutex_;
  std::condition_variable wait_cv_;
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

  if (state->IsNetworkThread()) {
    // Destruction from a network callback cannot join that thread.
    state->DetachSelf();
    state_.reset();
    return;
  }

  state->Shutdown();
  state_.reset();
}

void BackendClient::Start() {
  if (state_) {
    return;
  }
  auto state = std::make_shared<State>(options_, events_);
  state->StartThreads();
  state_ = state;
}

void BackendClient::Send(std::string text_frame) {
  auto state = state_;
  if (!state) {
    return;
  }
  state->SubmitText(std::move(text_frame));
}

void BackendClient::Close() {
  auto state = state_;
  if (!state) {
    return;
  }
  state->RequestClose(BackendEvent::DisconnectReason::kLocalClose, "local close",
                      WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS);
}

}  // namespace desktop_pet::client
