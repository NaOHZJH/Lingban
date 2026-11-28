# 会话数据结构草案 v0.1

状态：待确认。以下为建议结构，与 [communication-protocol.md](communication-protocol.md) 配套；不新增已确认的技术选择。

## Session：会话

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `session_id` | string | 会话标识 |
| `persona_id` | string | 固定人格标识 |
| `persona_version` | string | 人格版本，保持会话内一致 |
| `messages` | Message[] | 已提交的完整对话轮次 |
| `active_request_id` | string 或 null | 当前生成请求 |
| `created_at` / `updated_at` | string | UTC ISO 8601 时间 |

建议首次接受合法的新会话请求时创建会话。首阶段保存在进程内存中，重启后清空；会话数量、空闲过期时间和历史长度上限待定。

## Message：历史消息

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `message_id` | string | 服务端生成的消息标识 |
| `request_id` | string | 所属生成请求 |
| `role` | string | `user` 或 `assistant` |
| `content` | string | 完整文本 |
| `created_at` | string | UTC ISO 8601 时间 |
| `emotion` | string 或 null | 助手情绪；用户消息为 null |

固定人格由服务端独立维护，不作为普通历史消息存储；客户端不能通过用户消息覆盖人格或指定系统角色。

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

此结构仅在服务端使用。运行时另关联异步任务句柄和连接归属，任务句柄不序列化。任务结束后释放流和连接资源；已使用请求 ID 的记录随会话生命周期管理。

## 上下文规则建议

采用成功后整轮提交：

| 结果 | 处理 |
| --- | --- |
| 正常完成 | 将本轮用户输入与完整助手回复一起提交，再发送 `done(completed)` |
| 取消或失败 | 本轮输入与部分回复均不进入历史 |
| 生成期间断线 | 取消任务，不提交本轮 |
| 完成后断线 | 保留已提交轮次 |

客户端可展示部分回复，但它不进入下一轮模型上下文。若完成事件在断线时丢失，客户端可能无法确认提交状态；本版暂不提供断线状态同步，不自动重发。

模型输入按“固定人格 + 最近完整历史轮次 + 当前输入”组装。超过预算时删除最早的完整轮次，保留人格与当前输入；真实模型接入时确定预算及超长输入处理规则。

实施前重点确认：内存保存及重启清空、成功后整轮提交、取消和失败轮次不保留，以及会话资源上限。
