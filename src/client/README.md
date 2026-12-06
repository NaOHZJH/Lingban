# C++ 客户端通信工程

本轮范围为独立 C++ 通信库与开发调试 CLI：协议编解码、异步 WebSocket、请求控制、事件队列、自动化测试及与 Python 后端联调。源码已落盘，已完成 Windows MSVC Debug 构建、CTest 与 mock 后端联调。实施方案与边界见 [C++ 客户端通信实施方案](../docs/cpp-client-communication.md)。

## 技术基线

| 项目 | 选择 |
| --- | --- |
| 语言标准 | C++20 |
| 构建系统 | CMake ≥ 3.20 |
| 依赖 | Windows 原生 WinHTTP（系统库，链接 `winhttp.lib`）；协议 JSON 使用随仓库分发的 nlohmann/json v3.12.0 单头文件（MIT，`third_party/nlohmann/json.hpp`） |
| 依赖获取 | 无需下载或安装：头文件随源码分发，WinHTTP 由 Windows SDK 提供 |
| 测试 | CTest + 无第三方测试框架的断言程序；Python mock 后端联调脚本 |

网络通信使用 Windows 原生 WinHTTP WebSocket（2026-12-01 确认），构建不联网、不安装任何第三方库，只要求 Windows 8 及以上。该变更记录见《AI 服务端技术约束》的「2026-12-01 客户端网络库变更确认」。

## 目录结构

```text
src/client/
  CMakeLists.txt
  README.md
  protocol.cpp              # 协议编解码
  backend_client.cpp        # WinHTTP WebSocket 客户端
  controller.cpp            # 会话、请求、取消与片段排序
  include/desktop_pet/client/
    protocol.hpp            # 协议类型、编解码接口
    event_queue.hpp         # 有界、线程安全、终态优先的事件队列
    backend_client.hpp      # 异步 WebSocket 客户端
    controller.hpp          # 会话、请求、取消与片段排序
  tests/
    CMakeLists.txt
    protocol_tests.cpp
    controller_tests.cpp
    event_queue_tests.cpp
    run_integration.py      # 使用仓库 mock 后端的联调脚本
  tools/
    README.md
    ws_cli.cpp              # 仅开发联调，不安装
```

## 构建

以下命令在仓库根目录执行，`build` 为构建目录（已加入 `.gitignore`）。要求 Windows 8 以上、CMake 3.20 以上、Ninja 与可用的 C/C++ 编译器（配置与构建都不需要网络）。

编译器按 **Clang > MSVC(cl) > MinGW GCC** 自动选择：未显式指定编译器时，顶层 `CMakeLists.txt` 依次探测 `clang/clang++`、`cl`（需 VS 开发者命令行的 `INCLUDE`）、`gcc/g++`；显式 `-DCMAKE_C_COMPILER/-DCMAKE_CXX_COMPILER`、`CC`/`CXX` 环境变量或工具链文件优先。

顶层 `CMakeLists.txt` 同时构建客户端库/CLI/测试与桌宠宿主（`src/pet`）。宿主产物固定输出到 `build/`，与 `build/assets/` 同级：

```powershell
cmake --preset default        # 预设见根目录 CMakePresets.json：default(Release)/debug/release/clang/msvc/gcc
cmake --build --preset default

# 测试只在 Debug 生成
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

只要客户端、不编 GLFW 与桌宠：

```powershell
cmake --preset default -DDESKTOP_PET_BUILD_PET=OFF
cmake --build --preset default
ctest --preset default
```

也可以只配置通信库本身（产物在 `src/client/build`）：

```powershell
cmake -S src/client -B src/client/build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build src/client/build
ctest --test-dir src/client/build --output-on-failure
```

`clang`/`msvc`/`gcc` 预设强制指定编译器，构建目录分别在 `out/clang`、`out/msvc`、`out/gcc`；`msvc` 需要在 VS 开发者命令行里运行。所有预设的桌宠产物仍落在 `build/`，切换编译器时后编的会覆盖先编的。

### 第三方依赖

唯一的第三方头文件是 `third_party/nlohmann/json.hpp`（nlohmann/json v3.12.0，MIT，SHA-256 `AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63`），由 `protocol.cpp` 以 `#include <nlohmann/json.hpp>` 使用，包含路径是目标私有的，不会传给依赖方。许可证见 `third_party/nlohmann/LICENSE.MIT`。

升级该头文件时替换文件并更新上面的 SHA-256，然后重跑 CTest；协议行为若变化需重新对照后端 `src/ai_service/protocol/models.py`。

## 模块

### 协议层

`protocol.hpp` 对齐后端 `src/ai_service/protocol/models.py` 的 v0.1 语义：

- 客户端编码 `user_message`、`cancel`；服务端帧解码 `text_delta`、`emotion`、`done`、`error`。
- `session_id` / `request_id`：1–64 字符，仅 `[A-Za-z0-9_-]`。
- `user_message.text`：按 Unicode 码点计数；先按 Python `str.strip()` 等价规则去除首尾空白，再要求 1–8000 字符。
- 输入文本必须是合法 UTF-8；拒绝过长编码、代理区与超出 U+10FFFF 的序列。
- 序列化后的完整文本帧不得超过 64 KiB；解码入口同样拒绝超限原始帧。
- 错误帧允许 `session_id` / `request_id` 为 `null`，保留 `scope`、`retryable` 与错误码。
- `emotion` 缺失、非字符串或未知值回退为 `neutral`。
- 协议版本只接受精确的 `"0.1"`。

### BackendClient

- 用 WinHTTP 完成 HTTP Upgrade（`WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET` → `WinHttpSendRequest`/`WinHttpReceiveResponse` → 校验 101 → `WinHttpWebSocketCompleteUpgrade`）；握手、分帧与 ping/pong 由系统完成，不自行实现。
- 命令线程负责连接、发送与关闭，接收线程阻塞在 `WinHttpWebSocketReceive`；一次只有一个接收操作，片段在本地拼装。
- `Send()` / `Close()` 线程安全且不阻塞调用方：只把命令放入队列，由命令线程执行。
- 连接、握手、关闭分别有超时（`WinHttpSetTimeouts`、`WINHTTP_OPTION_WEB_SOCKET_CLOSE_TIMEOUT`）；连接建立后接收不设超时，避免空闲会话被误断。
- 接收侧累计片段，超过 64 KiB 按 1009 关闭；二进制帧按 1003 关闭；服务端关闭帧会回一个正常关闭并报告 `kRemoteClose`。
- 串行写队列；发送在命令线程一次一帧执行，句柄只在两个线程都退出后释放。
- `Send()` 积压（含已排队未发送和在途）按数量和字节数有界；超限产生 `send queue overflow` 断线事件，不静默丢帧。
- 不自动重连、不自动重发、不重放；仅支持 `ws://`，`wss://` 等正式端口与鉴权确定后再加。
- 析构时停止新命令、尝试有界关闭、等待线程退出后释放句柄；网络线程抛异常时也会投递断线事件，析构不会因对端无响应而挂起。

### EventQueue

- 有界、线程安全，`TryPop` 供 GLFW 主线程每帧消费，`WaitPop` 供 CLI/测试等待。
- `critical` 事件（连接、完成、错误、断开）不会被普通文本片段挤出队列。
- 溢出不会静默：所有淘汰/拒绝计入 `dropped()`。BackendClient 检测到原始帧队列溢出时会主动断开，让等待方收到终态，而不是静默丢失 `done`/`error`。

### ConversationController

- 主线程状态机；不直接碰 WinHTTP 句柄。
- 连续对话沿用 `session_id`，每次新请求生成新的随机 `request_id`。
- 单会话单在途请求；终态前拒绝新请求。
- 点击取消后立即过滤该请求后续 `text_delta` 与 `emotion`，但仍接受 `done(completed|cancelled)` 与服务端终态竞态。
- 按 `seq` 顺序交付；重复片段忽略，乱序片段进入有限缓存，缺口补齐后按序释放。
- 乱序缓存溢出，或 `done` 到达时仍有缺口：本地错误、关闭连接并结束等待，不跳过缺失片段后谎报成功。
- 严格区分 `scope=message` 与 `scope=request`：请求级错误结束目标请求且不补发缓存片段；消息级错误不影响其他请求；同 ID 的 `DUPLICATE_REQUEST` 不结束原请求。
- 取消被消息级 `REQUEST_NOT_FOUND` 拒绝时，取消的是 cancel 而非原 `user_message`，原请求继续等待自己的终态，点击停止后仍过滤后续片段。
- 控制器事件队列溢出不会静默丢文本或终态：清空积压、投递一个可消费的断线故障事件并结束等待，此后不会再报 `done` 成功。
- 断线结束当前等待；只有重新建立连接且处于空闲态才允许新请求。
- 本版不支持重启连接或多代连接。断线后必须由宿主显式重建 `BackendClient` 与 `ConversationController`，没有自动重放或自动恢复；同一实例的 `Start()` 只生效一次。

## 调试 CLI

构建产物 `desktop_pet_ws_cli` 只用于开发联调，没有 `install()` 规则，不进入正式安装包，也不承担后端进程管理。

```powershell
desktop_pet_ws_cli --host 127.0.0.1 --port 8000 --text "今天工作有点累" --session sess_demo
desktop_pet_ws_cli --host 127.0.0.1 --port 8000 --text "你好" --cancel-after-ms 100
```

参数：

- `--host`：默认 `127.0.0.1`。
- `--port`：必填，1–65535。
- `--text`：必填；本地校验失败时打印错误事件并以非零退出。
- `--session`：可选；省略时生成匿名会话 ID。
- `--cancel-after-ms`：发送成功后延迟指定毫秒取消。
- `--timeout-ms`：整体等待上限，默认 15000；超时退出码 3。

退出码：`0` 收到 `done`；`2` 参数错误；`3` 超时；`4` 错误终态/本地校验失败；`5` 断线。CLI 只打印协议事件，不读取或打印模型密钥。

### 与 mock 后端联调

先启动仓库内的开发后端（`--mock` 不访问真实模型）：

```powershell
$env:PYTHONPATH = "src"
python -m ai_service --port 8000 --mock --config <临时配置.toml> --data-dir <临时目录>
```

联调脚本会自动创建临时目录和占位配置、启动 mock 后端，并运行三种场景：

```powershell
.\.venv\Scripts\python.exe src\client\tests\run_integration.py --cli src/client/build/Debug/desktop_pet_ws_cli.exe
```

脚本不读取真实密钥。覆盖正常流式回复、生成中取消、连接拒绝。忙碌、重复请求、乱序片段等由 `controller_tests` 覆盖。

## GLFW 宿主接入示例

通信库不链接 GLFW，也不创建窗口。没有现成 GLFW 宿主时，只在主循环固定位置消费事件：

```cpp
desktop_pet::client::BackendOptions options;
options.host = "127.0.0.1";
options.port = "8000";

desktop_pet::client::BackendClient backend(options);
desktop_pet::client::ControllerTransport transport;
transport.send = [&backend](std::string frame) { backend.Send(std::move(frame)); };
transport.close = [&backend] { backend.Close(); };

desktop_pet::client::ConversationController controller(std::move(transport));
backend.Start();

// GLFW 主线程每帧调用；不要阻塞，不要从网络回调操作窗口。
desktop_pet::client::BackendEvent backend_event;
while (backend.events().TryPop(backend_event)) {
  controller.HandleBackendEvent(backend_event);
}

desktop_pet::client::ControllerEvent event;
while (controller.TryPopEvent(event)) {
  switch (event.type) {
    case desktop_pet::client::ControllerEvent::Type::kTextDelta:
      // 追加气泡文本
      break;
    case desktop_pet::client::ControllerEvent::Type::kEmotion:
      // 切换情绪动画
      break;
    case desktop_pet::client::ControllerEvent::Type::kDone:
    case desktop_pet::client::ControllerEvent::Type::kDisconnected:
      // 这些终态一定结束了在途请求，恢复输入。
      break;
    case desktop_pet::client::ControllerEvent::Type::kError:
      // 消息级错误可能只拒绝了别的消息；只有确实没有在途请求时才恢复输入。
      if (!controller.has_active_request()) {
        // 恢复输入
      }
      break;
    case desktop_pet::client::ControllerEvent::Type::kConnected:
      break;
  }
}
```

断线后本版不能重启同一实例。需要继续通信时，由宿主销毁并重建 `BackendClient` 与 `ConversationController`，不会自动重放旧请求。正式后端进程启动、就绪检测、退出协调、鉴权、端口发现和打包仍不在本轮范围，参数与 API 待确认。

## 当前状态

- 已落盘：CMake 工程、协议编解码、BackendClient、ConversationController、EventQueue、调试 CLI、控制器/队列测试与联调脚本。
- 已验证：Windows MSVC / CMake Debug 构建与 clang 23 + Ninja + CMake 4.4 Debug 构建；CTest 3 组通过；WinHTTP 网络层用本地 WebSocket 服务端验证了握手、文本收发、`\u` 转义解码、关闭握手与连接拒绝。
- 待验证：与仓库 Python 后端的完整 mock 联调（需先 `python -m venv .venv` 并安装 fastapi/uvicorn）、Release 构建、MinGW 构建、真实模型联调与真实网络中的超时/洪泛场景。
- 未实现且不在本轮范围：正式后端进程管理、鉴权、端口发现、GLFW 窗口/渲染、打包与安装。
