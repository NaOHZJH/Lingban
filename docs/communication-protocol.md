# 通信协议草案 v0.1

状态：待确认。本文包含实现建议，不代表已确认的技术选择；实现以 [AI 服务端技术约束](AI服务端技术约束.md) 为准。会话结构见 [session-data-model.md](session-data-model.md)。

## 消息格式

Python AI 服务与 C++ 客户端通过 WebSocket 交换 JSON（客户端使用已确认的 Boost.Asio + Boost.Beast，窗口框架为 GLFW），每个文本帧承载一个消息。开发用模拟客户端采用同一协议。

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

## 待确认建议

- 确认本草案字段、单会话串行规则、取消语义及错误码后再实施。
- WebSocket 监听范围建议为 `127.0.0.1`；端口分配与发现、鉴权、连接归属另行约定；C++ 通信模块直连 Python 后端已确认。会话 ID 不是访问凭证。
- C++ 客户端拉起后端的启动参数、就绪通知和退出协调另行约定；配置格式与具体路径、打包目标架构在对应模块开发时确认。

## 客户端实现对接

客户端技术选型不改变本草案的消息字段。实施步骤见 [C++ 客户端通信实施方案](cpp-client-communication.md)。main 当前保留早期协议草案；开发联调前应对齐 feat/ai-service 分支已确认的 v0.1 定稿及实现约定，不以本次选型更新推定旧草案待确认项已经定稿。
