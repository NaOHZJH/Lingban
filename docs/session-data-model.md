# 会话数据结构 v0.1（已确认）

状态：已确认（2026-11-29），与 [communication-protocol.md](communication-protocol.md) v0.1 配套，作为首周 MVP 的会话结构基线。以下结构已确认；未列出的上限值仍待明确。

## Session：会话

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `session_id` | string | 会话标识 |
| `persona_id` | string | 会话创建时记录的人格标识 |
| `persona_version` | string | 会话创建时记录的人格版本，会话内保持一致 |
| `messages` | Message[] | 已提交的完整对话轮次 |
| `active_request_id` | string 或 null | 当前生成请求 |
| `used_request_ids` | string[] | 已接受的请求 ID；用于重复请求检测和已结束取消的忽略 |
| `created_at` / `updated_at` | string | UTC ISO 8601 时间 |

仅在被接受的 `user_message` 到达时创建会话；被拒绝的消息和 `cancel` 不创建、不更新会话。首阶段保存在进程内存中，重启后清空。会话上限 100，空闲 30 分钟过期，历史最多 50 轮或 32,768 字符；超出时删除最早的完整轮次。失败后可能留下无消息的空会话，保留到空闲过期或容量回收，以维持请求 ID 记录。

## Message：历史消息

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `message_id` | string | 服务端生成的消息标识 |
| `request_id` | string | 所属生成请求 |
| `role` | string | `user` 或 `assistant` |
| `content` | string | 完整文本 |
| `created_at` | string | UTC ISO 8601 时间 |
| `emotion` | string 或 null | 助手情绪；用户消息为 null |

人格由服务端独立维护（默认使用内置只读资源，也可在运行时通过本机 HTTP 控制面切换），不作为普通历史消息存储；客户端不能通过用户消息覆盖人格或指定系统角色。

## RequestState：运行中请求

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `request_id` / `session_id` | string | 请求及所属会话 |
| `status` | string | `running`、`cancelling`、`completed`、`cancelled`、`failed` |
| `user_text` | string | 尚未提交的当前输入 |
| `assistant_buffer` | string | 已生成文本 |
| `next_seq` | integer | 下一文本片段序号，初始为 0 |
| `emotion` | string | 默认 `neutral` |
| `started_at` | string | UTC ISO 8601 开始时间 |
| `finished_at` | string 或 null | 结束时间 |
| `error_code` | string 或 null | 失败原因 |

此结构仅在服务端使用。运行时另关联异步任务句柄和连接归属，任务句柄不序列化。每个请求记录发起它的连接；同一会话同时只允许一个在途请求。断线只取消该连接发起的请求，已提交历史保留。任务结束后释放流和连接资源；已使用请求 ID 的记录随会话生命周期管理。

## 上下文规则

采用成功后整轮提交：

| 结果 | 处理 |
| --- | --- |
| 正常完成 | 将本轮用户输入与完整助手回复一起提交，再发送 `done(completed)` |
| 取消或失败 | 本轮输入与部分回复均不进入历史 |
| 生成期间断线 | 取消任务，不提交本轮 |
| 完成后断线 | 保留已提交轮次 |

客户端可展示部分回复，但它不进入下一轮模型上下文。若完成事件在断线时丢失，客户端可能无法确认提交状态；本版暂不提供断线状态同步，不自动重发。

模型输入按“当前人格 + 最近完整历史轮次 + 当前输入”组装。超过预算时删除最早的完整轮次，保留人格与当前输入。

2026-12-01 已确定超长输入处理规则（L1）：
- 输入预算按 token 估算：`context_window − max_output_tokens − 512`；CJK 字符 1.5 token/字、其余 0.25 token/字、每条消息另加 4，向上取整。
- 组装期按整轮从新到旧保留历史，放不下即丢弃最早轮次；**组装期裁剪不删除会话历史**，存储上限（50 轮 / 32,768 字符）独立生效。
- 当前输入连最小上下文都放不下时，返回消息级 `INVALID_INPUT`，不创建、不更新会话。
- 调用模型时携带 `max_tokens` 预留输出空间。
- 启发式压缩（丢弃早期助手回复）与滚动摘要尚未实现。

已确认：

- 首阶段保存在进程内存中、重启后清空。
- 仅被接受的 `user_message` 创建会话；被拒绝的消息和 `cancel` 不创建、不更新会话。
- 成功后整轮提交；取消、失败和生成期间断线的轮次不进入历史。
- 断线只取消该连接发起的在途请求；已提交历史保留；重连沿用同一 `session_id` 可继续历史，不重放丢失片段。
- 会话上限 100，空闲 30 分钟，历史 50 轮或 32,768 字符。
- 默认 `persona_id` / `persona_version` 来自服务端内置只读资源 `src/ai_service/resources/persona/default.md`；客户端不可通过 WebSocket 消息覆盖，会话创建时记录当时生效的人格值。

## 人格切换（2026-12-06）

服务端新增本机 HTTP 控制面接口 `GET /persona` 与 `POST /persona`，用于在运行时查询和切换人格；该接口不属于 WebSocket 消息协议，会话结构与协议 v0.1 均不因此改变。

切换成功后：

- 全部内存会话被清空（响应中的 `sessions_cleared` 为清空的条目数，包含尚未过期清理的空闲会话），被清空会话及其历史不再可继续。
- 清空会话同时清空其 `used_request_ids`；切换后客户端用同一 `session_id` 重发旧 `request_id` 会被当作新会话的新请求接受。
- 会话存储的人格更新为新的 `persona_id` / `persona_version`；此后新建会话记录新值，现有 WebSocket 连接的下一条 `user_message` 也使用新人格。
- 客户端仍只发送 `user_message`，`persona_id` / `persona_version` 仍由服务端记录，不作为消息字段。

人格切换仅对当前服务进程有效，服务重启后恢复内置“灵伴”人格（本次不持久化）。
