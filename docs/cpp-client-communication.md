# C++ 客户端通信实施方案

更新日期：2026-11-30。

状态：本轮可执行规划。协议、网络、请求控制、事件队列、调试 CLI 与测试源码已落盘，已完成 Windows MSVC Debug 构建、CTest 与 mock 后端联调。下文的“本轮实施选择”只用于本次客户端开发，不改变《AI 服务端技术约束》中已确认的记录。

## 已确认的选型与职责

- 客户端采用 C++ + GLFW；网络通信采用 Windows 原生 WinHTTP WebSocket（2026-12-01 确认，取代原 Boost.Asio + Boost.Beast）。
- Python 后端保留 FastAPI WebSocket，通过 JSON 文本消息提供服务。
- 用户负责 Python AI 服务、C++ 客户端通信模块与双端联调；职责范围不包含窗口、界面和角色渲染。
- 正式应用由 C++ 客户端启动并管理独立后端进程，继续交付完整 PyInstaller 单文件 `ai_service.exe`。
- 不引入 Qt 6 作为通信依赖，不自行实现 WebSocket 握手与分帧（握手、分帧、ping/pong 由 WinHTTP 完成）。

## 本轮范围

本轮把客户端通信做成可独立构建、测试和联调的 C++ 组件，再为后续 GLFW 宿主提供接入点。

| 交付项 | 内容 |
| --- | --- |
| 独立通信库 | C++ 静态库，包含协议编解码、异步 WebSocket 客户端和请求控制器，不依赖窗口或界面 |
| 调试 CLI | 仅供开发联调的命令行程序，使用同一通信库，不进入正式安装包 |
| 异步网络 | WinHTTP WebSocket：连接、握手、接收线程、串行写队列、关闭与错误事件 |
| 请求控制 | 会话/请求标识、单会话单在途请求、取消、过期片段过滤、终态处理 |
| 协议编解码 | 严格对齐 `src/ai_service/protocol/models.py`，含校验与单元测试 |
| 测试 | 协议单元测试；网络与请求控制的可重复测试；与 Python mock 后端联调 |
| GLFW 接入接口 | 线程安全事件队列与主线程消费方法；不创建窗口、不接管渲染循环 |
| 联调 | 使用开发用 Python 后端验证流式回复、情绪、取消、错误和断线 |

本轮明确不做：

- 正式后端进程启动、就绪检测、退出协调与进程清理；相关参数和 API 仍待约定。
- 正式监听地址、端口分配与发现、连接鉴权；仍按技术约束等待确认。
- 安装包、PyInstaller 集成、目标架构与安装布局；仍待确认。
- 窗口创建、GLFW 初始化、输入处理、气泡、动画和角色渲染。
- 断点续传、自动重放、自动重试或客户端自动重连；协议 v0.1 不提供这些能力。
- 将调试 CLI 或模拟客户端打入正式交付产物。

## 技术基线（本轮实施选择）

| 项目 | 选择 |
| --- | --- |
| 语言标准 | C++17 |
| 构建系统 | CMake ≥ 3.20 + Ninja；编译器优先级 Clang > MSVC(cl) > MinGW GCC（根目录 `CMakePresets.json`） |
| 依赖库 | Windows 原生：WinHTTP（系统库）；协议 JSON：随仓库分发的 nlohmann/json v3.12.0 单头文件（MIT） |
| 依赖获取 | 无需下载或安装：`third_party/nlohmann/json.hpp` 随源码分发；WinHTTP 由 Windows SDK 提供 |
| 产物 | `desktop_pet::client_protocol` 静态库、协议测试、后续网络/控制器库与 CLI |
| 测试框架 | CTest + 无第三方框架的断言测试程序，减少额外依赖 |

Boost 1.86.0 的固定版本与 FetchContent 方式已由 2026-12-01 的确认取代：客户端改用 WinHTTP WebSocket 与 nlohmann/json 单头文件，构建不联网、不安装任何第三方库，只要求 Windows 8 及以上。

如果本地平台无法使用 WinHTTP WebSocket API（低于 Windows 8），需要先说明原因并按技术约束的变更规则向用户确认，不自行换回其他网络库。

## 工程结构与构建

```text
src/client/
  CMakeLists.txt
  README.md
  protocol.cpp
  backend_client.cpp
  controller.cpp
  include/desktop_pet/client/protocol.hpp        # 协议类型与编解码接口
  include/desktop_pet/client/event_queue.hpp     # 有界线程安全事件队列
  include/desktop_pet/client/backend_client.hpp  # 异步 WebSocket 客户端
  include/desktop_pet/client/controller.hpp      # 会话/请求状态机
  tests/CMakeLists.txt
  tests/protocol_tests.cpp
  tests/controller_tests.cpp
  tests/event_queue_tests.cpp
  tests/run_integration.py                       # mock 后端联调脚本
  tools/README.md
  tools/ws_cli.cpp                               # 调试 CLI，不安装
src/pet/
  CMakeLists.txt                                 # 宿主目标，链接 desktop_pet::client_network
  chat.cpp / include/chat.hpp                    # 端口扫描、事件泵、断线重扫
  pet.cpp                                        # GLFW 主循环
  tools/chat_check.cpp                           # 无窗口自检，仅 Debug 构建，不进安装包
```

网络层测试采用与仓库 mock 后端的集成脚本，不额外引入 C++ 测试框架；控制器和事件队列使用无第三方依赖的断言测试程序。

顶层 `CMakeLists.txt` 是主入口：默认同时加入 `src/client/` 与 `src/pet/`，桌宠宿主产物固定输出到 `build/`（与 `build/assets/` 同级）。编译器未显式指定时按 Clang > MSVC(cl) > MinGW GCC 依次探测，也可用 `CMakePresets.json` 的 `clang`/`msvc`/`gcc` 预设强制指定。只构建客户端用 `-DDESKTOP_PET_BUILD_PET=OFF`，只构建通信库可直接配置 `src/client/`。构建、测试与依赖说明见 [src/client/README.md](../src/client/README.md)。

## 模块划分

| 模块 | 职责 | 本轮状态 |
| --- | --- | --- |
| 协议层 | 客户端消息编码、服务端帧解码、字段与大小校验 | 源码已落盘，待构建与测试 |
| BackendClient | WebSocket 解析、连接、握手、异步读、串行写、关闭和网络错误事件 | 源码已落盘，待构建与联调 |
| ConversationController | 管理 `session_id`、`request_id`、在途请求、取消过滤和终态 | 源码与单元测试已落盘，待构建与测试 |
| EventQueue | 网络线程到 GLFW 主线程的事件投递与消费 | 源码与并发测试已落盘，待构建与测试 |
| 调试 CLI | 参数解析、发送、打印事件、退出码 | 源码已落盘，待构建与联调 |
| BackendProcess | 后端启动、就绪、退出与清理 | 不在本轮范围 |
| 窗口与渲染 | 窗口、输入、气泡、情绪动画 | 不在本轮范围 |

界面不直接持有或操作 WebSocket；通信库不包含 GLFW 头文件或窗口生命周期。

## 分步实施

每一步应可独立构建和验证，再进入下一步。失败时先修复当前步骤，不在未验证的协议层上叠加网络代码。

### 步骤 1：协议编解码与测试

已落盘内容：

- `encode_user_message`、`encode_cancel`：校验 ID、UTF-8、去空白后的 Unicode 长度和完整序列化帧大小。
- `decode_server_message`：解码 `text_delta`、`emotion`、`done`、`error`，校验版本、字段、ID、`seq`、错误 `scope` 与 `retryable`。
- 错误帧的 `session_id` / `request_id` 允许为 `null`。
- 情绪未知、缺失或类型不正确时回退 `neutral`。
- 测试覆盖正常编解码、边界长度、非法 UTF-8、非法 ID、超长帧、错误帧与版本拒绝。

完成判据：

- CMake 配置成功，协议测试可构建并通过。
- 从编码结果可解析出与后端帧构造一致的字段和值。
- 与后端 `tests/test_protocol.py` 的语义逐项对照，无字段或错误分类差异。

当前只完成源码落盘；构建和测试结果待本机执行后补充。

### 步骤 2：异步 WebSocket 客户端

BackendClient 负责：

- 在独立命令线程完成连接与握手，再启动一个接收线程阻塞在 `WinHttpWebSocketReceive`；连接状态只在命令线程变更，接收线程只读。
- 用 WinHTTP 完成 HTTP Upgrade（`WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET` → `WinHttpSendRequest` → `WinHttpReceiveResponse` → 校验 101 → `WinHttpWebSocketCompleteUpgrade`）到用户传入的 URL（开发时默认路径 `/ws`，由参数传入，不内置正式端口）。
- 单个接收循环；一次只保留一个未完成读操作，片段在本地拼装。
- 串行写队列；发送在命令线程执行，一次只发一帧，不并发写同一连接。
- 接收侧自行累计片段并按 64 KiB 上限拒绝超长消息；二进制帧按协议错误处理（1003），超长按 1009 关闭。
- 配置连接、握手、关闭超时（`WinHttpSetTimeouts` 与 `WINHTTP_OPTION_WEB_SOCKET_CLOSE_TIMEOUT`）；连接建立后接收不设超时，避免空闲会话被误断；ping/pong 由 WinHTTP 处理，不新增应用层心跳。
- 提供连接成功、原始文本帧、关闭、网络错误事件。
- 不自动重连、不自动重发；断线后由上层结束等待。
- 关闭时停止接收新命令，排空写队列后执行关闭握手，等待两个线程退出，再释放句柄。

完成判据：

- 可连接开发用 Python 后端并收发文本帧。
- 连续发送多条消息时写出顺序稳定，无缓冲区生命周期错误。
- 服务端关闭、连接拒绝和超时都能产生明确事件，不崩溃。
- 超过 64 KiB 的输入帧被拒绝并按约定处理。
- 网络等待期间调用线程不被阻塞。

当前状态：实现与接口源码已落盘，已在 Windows MSVC Debug 构建，并用本地 WebSocket mock 服务端验证握手、发送、接收（含 `\u` 转义中文）、关闭与连接拒绝。连接、握手、关闭超时；关闭超时由 `RequestClose` 起算，排空写队列后发起关闭握手；发送积压（含已排队未发送）按数量和字节有界，溢出显式断线；串行写缓冲区生命周期；原始帧队列溢出时主动断开以产生终态。

### 步骤 3：请求控制

ConversationController 负责：

- 生成或沿用 `session_id`；每次新请求生成新的 `request_id`；ID 使用不含个人信息的随机值。
- 同一会话同时只允许一个在途请求；收到终态前不接受新请求。
- 取消时引用目标 `request_id`；立即忽略该请求后续 `text_delta` 与 `emotion`。
- 按 `seq` 接受片段，容忍重复或乱序；丢弃已取消或已终态请求的片段。
- 区分消息级错误与请求级错误：消息级错误不结束其他请求，请求级错误结束目标请求。
- 已接受请求恰好以一个 `done` 或请求级 `error` 结束；失败不补 `done`，也不补发缺口中的缓存片段。
- 乱序缓存溢出，或 `done` 到达时仍有缺口：本地错误、关闭连接并结束等待，不跳过缺失片段后报成功。
- 取消被消息级 `REQUEST_NOT_FOUND` 拒绝时，原请求继续等待自身终态且仍过滤片段；`DUPLICATE_REQUEST` 同样保留原请求。
- 控制器事件队列溢出时清空积压、投递一个可消费的断线故障事件并结束等待，此后不再报 `done` 成功。
- `SESSION_BUSY`、`DUPLICATE_REQUEST`、`REQUEST_NOT_FOUND` 等错误不自动重发。
- 断线时结束当前等待；本版不做状态同步或自动恢复。

完成判据：

- 用假传输或本地测试服务器覆盖完成、取消、取消后迟到片段、消息级错误、请求级错误、忙和重复请求。
- 取消后不再向上层交付目标请求的文本或情绪。
- 状态转换可重入检查，重复终态被忽略。

当前状态：`controller_tests.cpp` 已覆盖完成、取消、完成/取消竞态、迟到片段、消息级/请求级错误、同 ID `DUPLICATE_REQUEST`、取消被 `REQUEST_NOT_FOUND` 拒绝后继续、断线结束等待、乱序有限缓存、缓存溢出、`done` 缺口、队列溢出故障、最大 `seq` 和非法服务端帧；已通过 CTest 执行。

### 步骤 4：调试 CLI 与双端联调

CLI 能力：

- 必填 `--port` 与 `--text`；`--host` 默认 `127.0.0.1`，路径固定为 `/ws`，不内置正式端口。
- `--session` 指定或省略生成匿名会话 ID。
- `--cancel-after-ms <ms>` 在发送成功后延迟取消。
- `--timeout-ms <ms>` 限制整体等待；超时退出码 3。
- 打印连接、文本、情绪、完成、错误和断线事件；退出码区分完成、参数错误、超时、错误终态与断线。
- 不读取或打印模型密钥；不承担后端启动和进程管理。

当前状态：`tools/ws_cli.cpp` 与 `tests/run_integration.py` 已落盘。脚本使用临时目录、占位配置与 `python -m ai_service --mock`，不读取真实密钥；已运行通过。

联调顺序：

1. 启动 `python -m ai_service --port <port> --mock`。
2. 连接、发送中文文本，验证多条 `text_delta`、`emotion=neutral`、`done(completed)`。
3. 验证生成中取消、立即取消、取消后迟到片段过滤。
4. 验证同一会话连续请求、忙碌、重复请求和未知取消目标。
5. 验证非法 JSON/字段、协议版本不支持、超长输入和超长帧。
6. 验证断线与后端重启后的行为；确认不自动重发。
7. 使用真实模型验证长回复、超时、模型错误和取消。

CLI 仅用于开发调试与验收，不作为交付产物，不进入正式安装包。

### 步骤 5：GLFW 主线程事件消费接口

只提供接口，不创建窗口：

- 定义线程安全的 `EventQueue`，网络线程 `post`，GLFW 主线程在每帧调用 `drain`/`poll`。
- 事件包含连接状态、文本片段、情绪、完成、错误和关闭。
- 主线程调用 `Send()`/`Close()` 提交发送、取消和关闭命令，不直接操作 WinHTTP 句柄。
- 通信库不链接 GLFW；宿主接入时在主循环固定位置调用消费方法。
- 不添加渲染或动画逻辑；没有现成 GLFW 宿主时不创建窗口。

完成判据：

- 队列在多线程压力下不丢事件、不重复、不产生数据竞争（可用简单并发测试验证）。
- 主线程在等待网络时仍能处理自身事件（以接口级测试为准，不做窗口验收）。

当前状态：`EventQueue` 与 `ConversationController` 已提供主线程消费接口；`event_queue_tests.cpp` 覆盖终态优先、溢出计数、等待/关闭与并发投递。GLFW 宿主不存在，因此只提供消费示例，不创建窗口，也不做窗口验收。

### 步骤 6：本轮验收

| 项目 | 验收内容 | 状态 |
| --- | --- | --- |
| 构建 | 无外部依赖，直接配置、构建（WinHTTP + 随仓库分发的 nlohmann/json） | 待执行 |
| 协议 | 单元测试覆盖字段、UTF-8、长度、帧大小、错误帧与情绪回退 | 源码已落盘，待执行 |
| 网络 | 连接、发送、接收、关闭、拒绝、超时、64 KiB 限制 | 源码与联调脚本已落盘，待执行 |
| 请求控制 | 完成、取消、迟到片段、忙、重复、消息级/请求级错误 | 源码与单元测试已落盘，待执行 |
| 联调 | 与 mock 后端的完整场景；真实模型的长回复与错误 | 脚本已落盘，待执行 |
| GLFW 接口 | 事件队列可消费，不创建窗口 | 源码与并发测试已落盘，待构建与测试 |

本轮验收不包含正式进程管理、鉴权、端口发现、打包或安装环境验证。

## 协议实现约定

C++ 侧以 `src/ai_service/protocol/models.py` 为唯一对齐基准：

- 顶层字段固定为 `protocol_version`、`session_id`、`request_id`、`type`、`payload`；编解码不接受缺失或未知字段。
- `protocol_version` 只接受精确的 `"0.1"`；非字符串或缺失归 `INVALID_MESSAGE`，不支持的字符串归 `UNSUPPORTED_VERSION`。
- `session_id` / `request_id` 为 1–64 字符，仅允许 `[A-Za-z0-9_-]`。
- 客户端只编码 `user_message` 和 `cancel`；`cancel` 的 `payload` 必须为空对象。
- `user_message.text` 必须是合法 UTF-8；按 Unicode 码点计数，先去首尾空白，再要求 1–8000 字符。去空白规则对齐 Python `str.strip()` 的 Unicode 空白集合。
- 完整序列化文本帧不得超过 64 KiB；接收端在解析前检查原始字节数。
- `text_delta`：`seq` 为非负整数，`text` 为非空 UTF-8 字符串。
- `done.status` 只接受 `completed` / `cancelled`。
- `error`：允许 `session_id` / `request_id` 为 `null`；`scope` 只接受 `request` / `message`；`retryable` 为布尔值；错误码必须属于已确认枚举。
- `emotion`：未知、缺失或非字符串值回退 `neutral`。
- 本地校验失败抛出携带 `ErrorCode` 的 `ProtocolError`；协议层不自行发送错误帧，由网络/控制器按方向处理。

错误码与 `retryable` 映射保持与后端 `is_retryable` 一致：`SESSION_BUSY`、`MODEL_TIMEOUT`、`MODEL_UNAVAILABLE`、`RATE_LIMITED`、`INTERNAL_ERROR` 为 `true`，其余为 `false`。

## 线程与异步模型

- GLFW 主线程处理窗口事件、输入和渲染。
- 独立命令线程负责连接、发送与关闭，携带网络状态；接收线程阻塞在 `WinHttpWebSocketReceive`。
- 主线程调用 `Send()`/`Close()` 投递命令；网络线程通过线程安全事件队列把结果交给主线程。
- 同一连接的异步写操作由发送队列串行执行，发送缓冲区保留到写操作完成。
- 不在渲染线程执行阻塞式连接、读取或重连等待；不从网络回调直接操作窗口与渲染对象。
- 退出时停止接收新操作，有序关闭连接，等待网络线程结束，再销毁资源。连接、关闭和重连的超时及队列容量在实现时明确。

线程安排为推荐方案，具体实现仍需结合宿主工程确定。

## 消息与请求对接

按功能分支已确认的 v0.1 实现：客户端发送 `user_message`、`cancel`；接收 `text_delta`、`emotion`、`done`、`error`。

- 连续对话沿用 `session_id`，每次新请求使用新的 `request_id`；取消引用目标请求 ID。
- 单会话仅允许一个在途请求；点击取消后过滤该请求的后续文本，等待取消或完成终态后再提交下一轮。
- 按 `seq` 处理文本片段，容忍重复或乱序；区分消息级错误与请求级错误。
- 断线后停止等待旧请求；本版无断点续传、自动重放或请求自动重发。
- 同一后端进程内重连可沿用尚未过期或回收的内存会话；后端重启后历史清空。
- 后端模型凭据由后端配置管理；客户端只负责业务通信，不读取模型密钥。

## 进程集成仍待约定

| 事项 | 状态与内容 |
| --- | --- |
| 地址与端口 | 待确定：正式监听范围、端口分配与发现方式、端口冲突处理 |
| 鉴权 | 待确定：本机连接凭据的传递与校验；会话 ID 不作为凭证（当前依赖回环绑定 + 拒绝带 Origin 的请求） |
| 就绪 | 待确定：使用健康检查还是专用就绪通知，等待超时及失败展示 |
| 关闭 | **已约定（2026-12-02）**：父进程退出前 `POST http://127.0.0.1:<端口>/shutdown`，最多等待 5 秒，超时 `TerminateProcess` 强制结束；父进程异常崩溃由 Job Object kill-on-close 兜底 |
| 打包 | 待确定：目标架构、安装布局、后端可执行文件路径与进程管理 API |

进程启动成功不等于后端就绪。业务 `cancel` 仅取消生成请求，不代表关闭服务；关闭必须使用 `/shutdown`（仅通过 `python -m ai_service` 启动时可用，外部 uvicorn 加载时返回 503）。

2026-12-03：`src/platform` 已按用户要求落定进程托管——`CreateProcessW` 拉起 `pet.exe` 与 `ai_service`，端口在 `8000-8010` 内取第一个可绑定者、桌宠后台扫描同一区间，退出先向桌宠的全部顶层窗口投注册消息 `LingbanShutdown`（不猜主窗口，对话框开着也不会漏；等 5 秒兜底 `TerminateProcess`）再结束服务，Job Object 兜底；打包产物路径按 `<platform.exe 目录>\ai_service.exe` 预留。本机连接鉴权仍未实现。

## 当前状态与待验证项

- 已落盘：客户端 CMake 工程、协议编解码、BackendClient、ConversationController、EventQueue、调试 CLI、控制器/队列测试、mock 后端联调脚本与构建说明。
- pet 宿主已接入（2026-12-02）：`src/pet/CMakeLists.txt` 让 pet 链接 `desktop_pet::client_network`，气泡输入、流式输出、后台端口扫描（`127.0.0.1:8000-8010`，以 WebSocket 握手成功为准）与断线重扫；重连沿用原 `session_id`。构建为 CMake + Ninja + clang，`build/chat_check.exe` 为仅 Debug 构建生成的无窗口自检程序。
- 已验证（pet 侧，mock 后端）：两轮连续对话、后端晚于客户端启动、回复中断线提示与重连后继续收发；连接扫描与重连曾因关闭端口在本机需约 2s 才回绝而失效，现改为并发 TCP 探测 + 仅对监听端口做握手。
- 本版不支持重启连接或多代连接：断线后需宿主显式重建 `BackendClient` 与 `ConversationController`，没有自动重放或自动恢复（pet 已按此重建）。
- 已验证：Windows MSVC 19.44 / CMake 3.31 Debug 构建，CTest 3 组通过；clang 23 + Ninja + CMake 4.4 的 `--preset debug` Debug 构建（含 pet 与自检程序）通过，CTest 3 组通过；MinGW GCC 15.2（w64devkit）的 `--preset gcc` 编译通过，自检程序可启动；WinHTTP 网络层已用本地 WebSocket 服务端验证握手、收发、关闭与连接拒绝。
- 待验证：`--preset msvc`（需 VS 开发者命令行）、Visual Studio 多配置生成器（本机未安装）、与仓库 Python 后端的完整 mock 联调（需先创建 venv 安装 fastapi/uvicorn）、真实模型联调，以及真实网络中的握手/关闭超时、队列洪泛和断线重建。
- 未实现且不在本轮范围：后端进程管理、鉴权、端口发现、GLFW 窗口与渲染、打包与安装环境验收。
- 本节记录已执行结果；前文未覆盖的验收用例仍待执行，不因源码落盘而视为通过。

## 参考资料

- [WinHTTP WebSocket API](https://learn.microsoft.com/en-us/windows/win32/api/winhttp/nf-winhttp-winhttpwebsocketcompleteupgrade)
- [nlohmann/json](https://json.nlohmann.me/)
- [GLFW 线程与事件处理约束](https://www.glfw.org/docs/latest/intro)
- [项目技术约束](AI服务端技术约束.md)
- [通信协议 v0.1](communication-protocol.md)
- [会话数据结构 v0.1](session-data-model.md)
- [客户端工程构建说明](../src/client/README.md)
