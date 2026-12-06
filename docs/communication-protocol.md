# 通信协议 v0.1（已确认）

状态：已确认（2026-11-29），作为首周 MVP 的通信契约。消息字段、单会话串行、取消语义和错误码以本文为准；实现仍以 [AI 服务端技术约束](AI服务端技术约束.md) 为准。会话结构见 [session-data-model.md](session-data-model.md)。

## 消息格式

Python AI 服务与 C++ 客户端通过 WebSocket 交换 JSON（客户端使用 Windows 原生 WinHTTP WebSocket，窗口框架为 GLFW），每个文本帧承载一个消息。开发用模拟客户端采用同一协议。

```json
{
  "protocol_version": "0.1",
  "session_id": "sess_001",
  "request_id": "req_001",
  "type": "user_message",
  "payload": { "text": "今天工作有点累。" }
}
```

公共字段均必填：版本、会话 ID、请求 ID、消息类型为字符串，`payload` 为对象。无法解析输入或缺少标识时，错误响应中无法取得的 ID 可为 `null`。

建议由客户端生成不含个人信息的唯一 ID：连续对话沿用 `session_id`，每次生成使用新的 `request_id`；取消使用目标请求的 ID。服务端事件保留对应 ID。

## 消息类型

| type | 方向 | payload 示例 | 语义 |
| --- | --- | --- | --- |
| `user_message` | 客户端 → 服务端 | `{"text":"你好"}` | 提交当前输入；非空且非纯空白，长度上限待定 |
| `text_delta` | 服务端 → 客户端 | `{"seq":0,"text":"你好呀"}` | 追加非空文本；每个请求的序号从 0 递增 |
| `emotion` | 服务端 → 客户端 | `{"value":"neutral"}` | 情绪意图，具体动画由客户端决定 |
| `done` | 服务端 → 客户端 | `{"status":"completed"}` | 正常完成；取消完成使用 `cancelled` |
| `error` | 服务端 → 客户端 | `{"code":"MODEL_TIMEOUT","message":"回复超时，请重新发送。","retryable":true,"scope":"request"}` | 请求失败或输入消息被拒绝 |
| `cancel` | 客户端 → 服务端 | `{}` | 取消指定请求 |

情绪枚举为 `neutral`、`happy`、`sad`、`curious`。建议每个成功请求至多发送一次情绪，在 `done` 前发送；缺失或未知值回退到 `neutral`。

## 请求生命周期

- 正常顺序：`user_message → text_delta（多条）→ emotion（可选）→ done`。
- 建议每个会话只允许一个生成任务；忙碌时拒绝新请求。打断时先取消旧请求，收到终止事件后再发送新请求。
- 连接可用时，已接受的请求恰好以一个 `done` 或请求级 `error` 终止，终止后不再发送文本或情绪。失败后不追加 `done`。
- 接收消息与模型生成协调异步运行，生成期间仍能处理取消。取消时释放任务和流资源；上游不能立即停止时，停止交付其输出。
- 重复取消正在取消的请求不产生额外终止事件；取消已结束请求直接忽略；未知请求返回 `REQUEST_NOT_FOUND`。
- 取消与完成竞态以服务端首先确定的终态为准。客户端点击停止后立即忽略该请求后续片段。
- 断线时取消仍在生成的请求，客户端自行结束等待。本版不提供断点续传、自动重放或自动重试。
- 同一会话不复用请求 ID；客户端忽略已取消或过期请求的片段。

## 错误

`scope=request` 表示已接受的生成请求失败并终止；`scope=message` 表示输入消息被拒绝，不终止正在运行的其他请求或重复 ID 对应的原请求。

| code | 含义 |
| --- | --- |
| `INVALID_MESSAGE` | JSON、字段或类型不合法 |
| `UNSUPPORTED_VERSION` | 协议版本不支持 |
| `INVALID_INPUT` | 输入为空或过长 |
| `SESSION_BUSY` | 会话正在生成 |
| `DUPLICATE_REQUEST` | 请求 ID 已使用 |
| `REQUEST_NOT_FOUND` | 取消目标不存在 |
| `MODEL_TIMEOUT` | 模型调用超时 |
| `MODEL_UNAVAILABLE` | 模型不可用 |
| `RATE_LIMITED` | 请求受到限流 |
| `INTERNAL_ERROR` | 服务端内部错误 |

`message` 可供界面展示，不含密钥、堆栈或上游敏感信息；`retryable` 仅表示允许用户稍后重新发送。

## 定稿记录与实现约定

2026-11-29 用户确认以本草案 v0.1 定稿，并确认以下实现约定。消息字段、单会话串行、取消语义和错误码以本文为准。

### 连接与会话（方案 A）

- 会话状态按 `session_id` 管理，不将连接永久绑定到会话。
- 每个请求记录所属连接；同一会话同时只允许一个在途请求。
- 断线只取消该连接发起的在途请求，不提交本轮；已提交历史保留。
- 重连沿用同一 `session_id` 可继续内存历史，但不重放丢失片段。

### 错误与关闭

- 无法解析 JSON、缺字段或字段类型不合法：返回 `INVALID_MESSAGE`，`scope=message`；能取得的 ID 回显，取不到的为 `null`；保留连接。
- 协议版本字符串不支持：返回 `UNSUPPORTED_VERSION`，`scope=message`、`retryable=false`；发送后以 1008 关闭连接。
- 协议版本缺失或不是字符串：归 `INVALID_MESSAGE`，保留连接。
- 错误帧的 `protocol_version` 固定为 `"0.1"`。
- 请求级错误终止该请求；消息级错误不影响其他请求或原请求。

### 情绪

- 每个成功请求至多发送一次情绪，在全部 `text_delta` 之后、`done` 之前发送。
- 缺失或无效时服务端发送 `neutral`。
- 客户端允许 `emotion` 出现在 `done` 前的任意位置。

### 资源上限

| 项目 | 上限 |
| --- | --- |
| `user_message.text` | 8,000 个 Unicode 字符（去首尾空白后） |
| 会话数量 | 100 |
| 会话空闲过期 | 30 分钟 |
| 历史长度 | 50 轮或 32,768 字符 |
| WebSocket 单帧 | 64 KiB |

超过 64 KiB 的 WebSocket 帧直接以 1009 关闭连接。

### 请求与标识

- `cancel` 按 `(session_id, request_id)` 匹配；已接受请求 ID 保留到会话结束。
- 取消已完成、已取消、失败或取消中的请求直接忽略；未知请求返回 `REQUEST_NOT_FOUND`。
- 只有已接受的生成请求占用请求 ID；被 `SESSION_BUSY`、`INVALID_INPUT` 等拒绝的 ID 可复用。
- 重复 `user_message` 返回 `DUPLICATE_REQUEST`，不影响原请求。
- 只有被接受的 `user_message` 创建会话；被拒绝的消息和 `cancel` 不创建、不更新会话。
- `session_id` / `request_id` 为 1–64 字符，仅允许 `[A-Za-z0-9_-]`。
- `text_delta.seq` 从 0 连续递增；客户端容忍重复或乱序片段。
- 本版无应用层心跳，依赖 WebSocket ping/pong；不提供断点续传或自动重放。
- 协议版本只接受精确的 `"0.1"`。
- `done.status` 仅 `completed` 或 `cancelled`；失败只发送 `error`，不追加 `done`。
- `retryable` 为 `true` 的错误码：`SESSION_BUSY`、`MODEL_TIMEOUT`、`MODEL_UNAVAILABLE`、`RATE_LIMITED`、`INTERNAL_ERROR`；其余为 `false`。

### 人格切换（HTTP 控制面，2026-12-06）

人格切换通过本机 HTTP 接口 `GET /persona` / `POST /persona` 完成，属于服务端控制面，不属于 WebSocket 消息协议。该接口不新增、不修改本文 v0.1 的任何消息类型、字段或语义；WebSocket 仍只承载 `user_message`、`text_delta`、`emotion`、`done`、`error`、`cancel`。切换成功后服务端清空内存会话并更新后续会话的人格，客户端无需改动协议实现。

## 仍待确认

- WebSocket 监听范围建议为 `127.0.0.1`；端口分配与发现、鉴权、连接归属另行约定；C++ 通信模块直连 Python 后端已确认。会话 ID 不是访问凭证。
- 后端进程启动参数与就绪通知另行约定；退出协调已于 2026-12-02 约定（`POST /shutdown`，客户端等待 5 秒后强制结束）；打包目标架构在对应模块开发时确认。

## 客户端实现对接

C++ 客户端采用 GLFW，网络通信使用 Windows 原生 WinHTTP WebSocket（2026-12-01 起取代 Boost.Asio + Boost.Beast）。选型变更不改变本文已确认的 v0.1 消息语义。模块划分、实施步骤与联调清单见 [C++ 客户端通信实施方案](cpp-client-communication.md)。
