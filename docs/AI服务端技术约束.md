# AI 服务端技术约束

记录日期：2026-11-28；客户端选型与职责更新：2026-11-30。

本文件记录用户确认的服务端技术选择。后续如需调整或补充这些选择，必须先向用户说明拟变更内容及原因，获得确认后再改动，不得自行替换技术方案。

## 已确认的约束

| 项目 | 已确认内容 |
| --- | --- |
| 开发职责 | 用户负责 Python AI 服务、C++ 客户端网络通信模块及双端联调；窗口、界面和角色渲染不因此纳入用户职责 |
| 客户端技术栈 | 使用 C++ + GLFW；网络通信采用 Windows 原生 WinHTTP（WebSocket API） |
| 服务端开发语言 | 仅使用 Python 实现服务后端，开发版本为 Python 3.13 |
| WebSocket 框架 | 使用 FastAPI 提供 WebSocket 服务 |
| 模型与语音调用 | LLM 与 TTS 严格采用异步调用，流式接收与任务取消同样采用异步处理 |
| 客户端调用接口 | 由 Python 后端提供 WebSocket 服务，C++ 客户端通过 Windows 原生 WinHTTP WebSocket 直接连接后端 WebSocket |
| 正式应用启动方式 | Python 后端进程由 C++ 客户端作为独立子进程启动并管理，服务端随客户端同时启动 |
| 开发调试启动方式 | 允许通过命令行直接调用 Python 启动服务，不依赖客户端进程管理 |
| 模拟客户端 | 仅作为开发调试与验收工具，不作为交付产物，不打入正式安装包 |
| 后端打包工具 | PyInstaller 单文件（2026-12-06 确认仅保留这一条打包路径） |
| 后端产物形式 | 使用单文件模式（onefile），交付单个可执行程序，资源与依赖打包在内 |
| 配置位置 | 单一 `settings.conf` 与 `platform.exe` 同目录（构建根目录），由 platform 维护并传给服务；日志与数据仍在用户数据目录 |
| 运行数据位置 | 日志与持久化数据放在用户数据目录；程序及只读资源随安装包分发 |
| 配置加载时机 | 服务端启动时读取配置文件 |
| 变更规则 | 如需调整或补充，先提示用户并获得确认，再进行改动 |

## 尚未确定的实现细节

以下仅记录需要后续讨论的事项，不代表已经选择或新增的技术要求。

| 事项 | 待明确内容 |
| --- | --- |
| WebSocket 接入细节 | C++ 通信模块直连 Python WebSocket 已确认；监听地址、端口分配与发现、连接鉴权待确认 |
| 后端集成细节 | PyInstaller 单文件已确认（Nuitka 已于 2026-12-06 移除）；产物为与 `platform.exe` 同目录的 `ai_service.exe`；C++ 客户端安装后的依赖布局待约定；目标架构在正式开发打包与分发模块时再确认 |
| 生命周期协调 | 客户端负责拉起与管理服务；具体启动参数、就绪通知、退出超时及清理机制待确定 |
| 配置规范 | 已于 2026-11-29 确认，见下文确认记录；新增配置字段仍需确认 |
| 流式输出与取消 | 协议语义已于 2026-11-29 确认；具体实现与上游取消能力待落实 |

配置格式与具体路径已按 2026-11-29 确认记录执行；目标架构与打包细节仍待确认，不作为当前规划或无关模块开发的前置条件。进入对应模块的正式开发时，再向用户提出方案并确认；此前不擅自固定这些选择。

## 客户端与服务端协作流程

以下流程规定双方协作职责。客户端与 Python 后端的业务通信已确定使用 WebSocket，用户输入、流式回复、情绪、取消及完成或错误事件均通过该连接传递。C++ 客户端作为父进程启动以单文件模式打包的 Python 后端（PyInstaller）；启动时读取本机用户数据目录中的配置。

| 步骤 | 客户端职责 | Python 后端职责 |
| --- | --- | --- |
| 1 启动服务 | 随客户端启动，通过进程管理模块拉起 Python 后端，按约定传入本机配置路径 | 接收启动参数，进入初始化流程 |
| 2 初始化与就绪 | 等待就绪通知；初始化失败时展示错误 | 读取并校验配置，初始化模型调用模块，报告就绪或启动失败，并提供 WebSocket 连接地址 |
| 3 建立通信 | 按约定建立 WebSocket 连接，处理连接失败和断开 | 接受 WebSocket 连接，按最终约定完成身份校验和消息处理 |
| 4 提交输入 | 发送包含 session_id、request_id 的用户消息 | 校验输入，管理会话与请求，组装上下文并调用模型 |
| 5 交付回复 | 接收文本片段、情绪、完成或错误事件；负责气泡、动画和其他表现 | 持续输出文本片段，交付情绪意图及明确的终止事件 |
| 6 取消与打断 | 停止旧内容的展示，发送对应 request_id 的取消消息，忽略过期片段 | 取消对应请求；上游无法立即取消时停止交付该请求内容；按约定处理会话记录 |
| 7 退出与清理 | 客户端退出时通知后端关闭；负责退出超时后的进程清理 | 停止接收新请求，结束进行中的任务，释放资源并退出 |

## 工作职责与交付边界

| 工作内容 | AI 服务开发方负责 | 客户端开发方负责 |
| --- | --- | --- |
| 核心业务 | Python 配置加载、模型调用、会话、上下文及后续记忆能力 | C++ + GLFW 桌面宿主、窗口、角色渲染和用户交互 |
| 通信接口 | 后端消息处理、流式输出、情绪意图、取消和错误返回 | 连接建立、消息发送、回复接收与展示 |
| 进程生命周期 | 启动入口、就绪与失败通知、正常关闭处理 | 通过进程管理模块拉起后端、等待就绪、进程管理和退出协调 |
| 交付与集成 | 完整单文件产物（PyInstaller `ai_service.exe`）、构建配置、依赖与启动说明、无密钥配置示例、接口文档和测试方法 | 将完整产物集成到 C++ 客户端安装包，保留依赖布局，配置后端进程启动并完成安装后的连接与打包验证 |
| 联调 | 使用仅供开发的模拟客户端验证后端，并协助定位服务端问题；模拟客户端不纳入交付产物 | 验证真实客户端调用、交互展示与生命周期集成 |

上表按组件划分职责，不代表由不同人员分别实现。用户负责 Python AI 服务及客户端中的 C++ 网络通信模块，包括连接、消息编解码、请求状态和双端联调；界面展示与角色渲染仍由客户端相应模块负责。进程管理模块的实现分工与平台 API 在集成阶段约定。网络通信直接使用 Windows 原生 WinHTTP WebSocket（2026-12-01 起，取代 Boost.Asio + Boost.Beast），不再采用 Rust 转发层。

消息结构、协议版本、请求与会话标识、取消后的记录规则、错误码和终止语义已按《通信协议》v0.1 与《会话数据结构》v0.1 确认（2026-11-29）；仍待明确的实现细节见协议文档的“定稿记录与遗留事项”。

WebSocket 服务需共同明确本机监听范围（建议 127.0.0.1）、端口分配与发现、连接鉴权。客户端进程管理不能代替业务通信协议；具体启动、就绪与退出机制仍需约定。

## 开发调试与正式运行边界

- 开发调试阶段允许在命令行直接调用 Python 启动 FastAPI 服务，用模拟客户端验证 WebSocket、模型调用、流式回复、取消和异常处理，无需等待 GLFW 客户端界面完成。
- 模拟客户端仅保留为开发工具，不属于后端交付产物，也不随正式客户端安装包分发；接口文档和测试方法仍按原计划交付。
- 正式应用中的 Python 后端进程由 C++ 客户端启动和管理，不要求用户手动运行 Python 或另外启动服务。
- 开发阶段直接启动验证不能替代正式产物的 客户端拉起后端、退出及安装环境验收。

## 异步调用约束

- LLM 与 TTS 的请求、等待响应和流式读取必须使用异步接口，不得在 FastAPI 的异步处理路径中直接调用同步网络客户端或阻塞式 SDK。
- 仅把函数声明为 async 并不满足要求；实际模型和语音调用链也必须异步。SDK 选型需验证异步调用、流式读取、超时和取消能力。
- 模型或语音生成期间，服务应能继续处理 WebSocket 消息及取消请求；生成任务需可追踪、可取消，并在结束、断线或服务关闭时按约定清理。
- 不得默认以线程包装同步 LLM/TTS 调用替代已确认的异步接口要求；若依赖无法满足，需先说明原因并向用户确认方案。
- TTS 的异步约束适用于后续语音模块，不将 TTS 提前纳入首周 MVP。

## 打包与数据目录约束

- 后端交付完整目录，不能只交付其中的可执行文件；客户端集成时需确保运行库和资源仍可被后端定位。
- 程序与只读资源随安装包分发；可写配置、日志及后续会话或记忆数据放在用户数据目录，不写入安装目录。
- 配置示例不包含真实密钥。用户数据与发布产物分开，替换程序版本时应保留已有用户配置和数据。
- 应用目录名称、配置文件格式及初始化策略已于 2026-11-29 确认；打包相关细节仍待确认。
- 验收需覆盖无预装 Python 的目标环境、客户端启动后端、WebSocket 连接、用户目录配置读取、资源定位、正常退出与版本替换后的数据保留。

## 与现有计划的关系

《AI电子桌宠7天工作流程》是完整产品的开发参考，包含窗口、界面与渲染任务；这些任务不属于此次扩展的用户职责，客户端网络通信与双端联调则由用户负责。后续服务端工作以本文件中的技术约束为准。

计划中的“两端可独立启动”仅适用于开发调试。开发调试允许命令行直接调用 Python；正式应用中的 Python 后端进程仅由 C++ 客户端启动。

## 2026-11-29 配置模块确认

用户已确认：TOML；platformdirs 定位系统用户数据目录；应用目录名 DesktopPet。
Windows 默认 %LOCALAPPDATA%\DesktopPet，包含 config.toml、logs、data。
--data-dir 覆盖数据根目录及默认配置位置；--config 只覆盖配置文件位置，两者要求绝对路径。
配置启动时集中读取校验，缺失或无效时非零退出；不自动生成、不写回、不热更新。
允许配置文件明文保存 api_key，也保留 api_key_env 环境变量引用；二者互斥，避免来源歧义。
字段与使用规则见 README 的“配置与路径”。此确认取代上文配置格式、路径及缺失处理的待确认状态。
正式监听、鉴权、后端进程就绪与退出协议、目标架构仍待确认。

## 2026-11-29 通信协议确认

用户已确认以《通信协议》v0.1 和《会话数据结构》v0.1 定稿，作为首周 MVP 的通信与会话基线。消息字段、单会话串行、取消语义和错误码已确认；连接与会话采用方案 A，具体实现约定见协议文档的“定稿记录与实现约定”。

WebSocket 监听、端口发现、鉴权、后端进程启动与就绪/退出协议、打包目标架构仍待确认。

## 2026-11-30 真实模型接入确认

用户确认：真实模型走 OpenAI 兼容接口。实现采用 `openai` SDK 的 `AsyncOpenAI` 客户端，`base_url` 指向任意兼容端点（DeepSeek、OpenAI、本地 vLLM/Ollama 等），`model` 与 `api_key` 来自既有配置。该客户端满足异步调用约束：严格异步、流式读取（`stream=True`）、总时长超时（`asyncio.timeout`）与任务取消（`asyncio.CancelledError` 传播并关闭上游流），`max_retries=0` 关闭隐式重试。

本步仅接入真实文本回复；结构化情绪输出尚未实现，情绪沿用“缺失即 `neutral`”，留待情绪模块。`--mock` 为开发调试开关，保留离线无密钥调试，不作为交付能力。

## 2026-11-30 客户端选型与职责确认

用户已确认客户端采用 C++ + GLFW，客户端网络通信采用 Boost.Asio + Boost.Beast；用户同时承担 Python 后端与 C++ 通信模块的开发和联调。该确认取代原 Tauri 2 / Rust 转发 / Tauri Sidecar 相关约束。

> 其中 Boost.Asio + Boost.Beast 的选型已被 2026-12-01 的「客户端网络库变更确认」取代，现为 WinHTTP WebSocket + nlohmann/json。

保留 Python 3.13、FastAPI WebSocket、异步 LLM/TTS、PyInstaller onedir 及用户数据目录分离方案。Qt 6 不作为本项目通信依赖，也不自行实现 WebSocket 握手与分帧。

实施建议、模块边界和验收步骤见 [C++ 客户端通信实施方案](cpp-client-communication.md)。该文中的线程安排、类名、进程管理 API 与具体依赖版本均为实施建议或待确认项，不能视为用户已确认的额外选型。

## 2026-11-30 情绪输出方案确认

用户确认情绪输出采用方案 A（真实模型在回复末尾输出 `[emotion:<neutral|happy|sad|curious>]` 结构化标记）+ 统一接缝 + 规则兜底。服务端解析并剥离该标记后发 `emotion` 帧；未输出合法标记时用规则分类兜底。情绪来源差异收敛在 LLM 适配层，统一通过 `LLMChunk.emotion` 交付，不改动 WebSocket 与协议 v0.1 语义。此方案为未来切换独立情绪来源（二次分类或专用情绪模型）预留了接缝，但当前不引入额外调用。

## 2026-12-01 上下文预算确认

用户确认新增两个配置字段：`[model].context_window`（默认 32768，至少 4096）与 `[model].max_output_tokens`（默认 1024）；两者为整数，且 `context_window` 必须比 `max_output_tokens` 大 1536 以上。输入预算按 `context_window − max_output_tokens − 512` 计算。

用户确认：当前输入连最小上下文（人格 + 当前输入）都放不下时，返回消息级 `INVALID_INPUT`，不创建会话，不采用静默截断。历史按整轮从新到旧在组装期裁剪，不删除会话存储；存储上限（50 轮 / 32,768 字符）保持不变。调用模型时携带 `max_tokens = max_output_tokens`。启发式压缩与滚动摘要不在本轮范围。

## 2026-12-02 进程关闭约定确认

用户与客户端开发人员协调后确认：父进程退出前向 `POST http://127.0.0.1:<端口>/shutdown` 请求关闭，响应返回后后端执行生命周期清理并退出；客户端最多等待 5 秒，超时仍未退出则调用 `TerminateProcess` 强制结束。父进程异常崩溃时由客户端 Job Object（kill-on-close）兜底。

服务端实现：关闭端点拒绝带 `Origin` 的请求（403），未就绪或无关闭回调时返回 503；仅通过 `python -m ai_service` 启动时可用。关闭阶段等待在途任务上限设为 1.5 秒（最坏 3 秒），保证在客户端的 5 秒窗口内完成退出。`/shutdown` 的 token 鉴权为后续可选加固，当前依赖回环绑定与 Origin 拒绝。
## 2026-12-01 客户端网络库变更确认

用户确认：客户端网络通信改用 Windows 原生 WinHTTP WebSocket API（`WinHttpOpen` / `WinHttpWebSocketCompleteUpgrade` / `WinHttpWebSocketSend` / `WinHttpWebSocketReceive` / `WinHttpWebSocketClose`，WinHTTP 本身运行在 Winsock 之上），不再使用 Boost.Asio 与 Boost.Beast；协议 JSON 编解码改用随仓库分发的 nlohmann/json 单头文件（v3.12.0，MIT，`third_party/nlohmann/json.hpp`），不再使用 Boost.JSON。

该确认取代 2026-11-30 记录中的 Boost.Asio + Boost.Beast 选型。Python 3.13、FastAPI WebSocket、异步 LLM/TTS、GLFW、PyInstaller onedir 及用户数据目录分离方案保持不变；“不自行实现 WebSocket 握手与分帧”的约束继续有效，握手、分帧与 ping/pong 由 WinHTTP 完成。

客户端构建因此不再需要下载或安装任何第三方库，只要求 Windows 8 及以上（`WinHttpWebSocketCompleteUpgrade` 的最低版本）。实施细节见 [C++ 客户端通信实施方案](cpp-client-communication.md) 与 [src/client/README.md](../src/client/README.md)。

## 2026-12-01 Rust 方案评估记录

评估结论：不采用 Rust，客户端保留 C++ + WinHTTP WebSocket 实现。

评估前提：本机 Rust 1.100.0（`x86_64-pc-windows-msvc`）可用；仓库无既有 Rust 代码。

| 形态 | 估算 | 未采纳原因 |
| --- | --- | --- |
| 仅网络层换 Rust（staticlib + C ABI） | 约 1 周 | 已零依赖且验证通过的 WinHTTP 实现会被替换为 tokio-tungstenite + FFI 边界；引入双语言维护、panic 跨 FFI、CRT 一致性与混合调试风险，且不再使用 WinHTTP 原生栈 |
| 整个客户端换 Rust（winit + OpenGL + 托盘） | 2–4 周 | 同时推翻 GLFW 选型与界面/渲染分工，托盘、对话框、动画、中文排版需重做 |
| Rust sidecar 进程 | 约 1 周 | 多进程编排落在“进程管理仍待约定”的未决范围，启动/退出协调与打包复杂度上升 |

保留条件：若后续目标变为跨平台，或明确要单语言实现，应重新评估并优先按「整体 Rust」立项，不做“仅网络层 FFI”的折中。

## 2026-12-06 人格切换接口确认

用户确认新增本机 HTTP 控制面端点 `GET /persona` 与 `POST /persona`，用于查询和运行时切换人格。该接口与本机回环绑定，并拒绝带 `Origin` 的请求（规则与 `/shutdown` 一致）。

- `GET /persona`：服务就绪时返回 `200` `{"persona_id","persona_version"}`，未就绪返回 `503`。
- `POST /persona`：请求体为 JSON 对象，必须且只能包含 `id`、`version`、`system_prompt` 三个字符串字段。`id` / `version` 匹配 `^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$` 且不含控制字符；`system_prompt` 去除首尾空白后非空、不含 NUL、有效 UTF-8、不超过 256 KiB，并通过现有 `ContextBudget` 校验。请求体上限 512 KiB。
- 状态码：带 `Origin` 返回 `403`；未就绪 `503`；有在途对话请求 `409`；请求体超过 512 KiB `413`；JSON/字段/格式非法 `400`；提示词超出上下文预算 `422`。
- 切换成功后返回 `200` `{"status":"ok","persona_id","persona_version","sessions_cleared"}`；清空全部内存会话并更新会话存储的人格，后续新会话及现有 WebSocket 连接的下一条 `user_message` 使用新人格。
- 人格仅在当前服务进程内有效，服务重启后恢复内置“灵伴”人格；本次不做持久化。
- 与 `/shutdown` 类似，`GET/POST /persona` 仅在通过 `python -m ai_service` 启动时可用：`app.state.control_enabled` 默认 `False`，由 `__main__.py` 设为 `True`；外部 uvicorn 直接加载 `ai_service.app:app` 时返回 `503`。
- 该接口属于 HTTP 控制面，不属于 WebSocket 消息协议；不修改通信协议 v0.1 与会话结构。人格持久化、额外鉴权等后续事项另行确认。

## 2026-12-06 角色卡 persona.md 预置确认

用户确认：`$BUILD$/assets/<角色>/persona.md` 作为角色卡，由 pet 在第一条用户消息前通过已确认的 `GET/POST /persona` 预置到 ai-service；不修改 WebSocket 协议 v0.1、会话结构或 platform 生命周期。

- 角色卡为 UTF-8，不超过 256 KiB；整个文件作为 system prompt，情绪标记等全局输出约定写入每个 persona.md，服务不追加。
- pet 生成合法 ASCII 标识：`id` 来自角色目录、`version` 来自 persona.md 内容；同一 id/version 不重复切换，避免普通重连清空会话。
- 缺失 persona.md 时使用 `src/ai_service/resources/persona/default.md`；该文件只声明默认桌宠身份及必要的全局输出约定，pet 在构建期生成同源默认卡（`lingban/1`）。
- 角色卡非法、服务不支持 `/persona`、或服务返回 `400/413/422` 时，pet 不建立对话并在气泡提示；`503/409` 或网络错误退避重试，连续失败后提示。
- 人格仍只在服务进程内有效；服务重启后恢复 default.md，pet 重连时自动重新预置。
- 修改 default.md 后需重新构建 pet（CMake 重新生成默认卡）；旧服务进程仍在运行时需重启服务。修改 persona.md 后需重启 pet 生效，当前不做热重载。

## 2026-12-06 设置页提供商收敛确认

用户确认 platform 设置页的 AI 服务仅保留 DeepSeek 与自定义两个预设；后端 ai-service 继续按 OpenAI 兼容接口解析（`AsyncOpenAI` + `base_url/model/api_key`），不引入 provider 字段、后端白名单或按提供商分支。

- DeepSeek 预设：`base_url = "https://api.deepseek.com"`（官方 OpenAI 格式地址；旧配置的 `/v1` 与尾斜杠仍识别为 DeepSeek 并规范化为该地址），模型 `deepseek-flash`、`deepseek-v4-pro`。这是官方 API 的 model ID；`DeepSeek-V4.1-Flash-1017` 是模型版本名，不能作为 `model` 传参，`deepseek-v4-flash` 已退役。
- 空 `base_url` 的配置默认选中 DeepSeek；旧 OpenAI / Ollama 地址落到“自定义”，地址保持可编辑。模型下拉保持可编辑，预设只是候选项。
- 这两个模型默认开启 thinking（effort=high），思维链在 `reasoning_content`、正文在 `content`。本次不改后端请求参数、不发送 `thinking` 字段；“自定义”仍可指向任意 OpenAI 兼容端点。
- 若真实调用出现首字延迟过长、或 `max_output_tokens` 被思维链占满导致正文为空，再单独确认是否增加 thinking 开关（配置项或按 base_url 附加 `extra_body`）。

## 2026-12-06 后端打包实现确认

- 使用 PyInstaller 单文件打包 `ai_service`，产物固定为 `<仓库>/build/ai_service.exe`，与 `pet.exe`、`platform.exe` 并列；platform 优先拉起 `<platform.exe 目录>\ai_service.exe`，找不到再退回 `.venv` 的 `pythonw -m ai_service` 与 `py -3.13`。
- 入口为 `packaging/entry.py`（保持 `ai_service` 包上下文并转发 `__main__.main`）；spec 把 `src/ai_service/resources` 放到 `ai_service/resources`，并收集 `uvicorn` / `openai` / `websockets` 子模块与 `anyio._backends._asyncio`；`ai_service.tests`、`ai_service.tools` 不打包。
- 采用 console 构建；platform 以 `CREATE_NO_WINDOW` 拉起，不弹控制台窗口。入口在标准流为 `None` 时兜底到 `os.devnull`，保证无控制台启动时 uvicorn 日志不报错。
- `websockets` 调整为运行时依赖（uvicorn WebSocket 必需）；PyInstaller 放在 `packaging` extra，不进入运行时依赖。
- CMake 在 Release 构建里通过 `ai_service_exe`（ALL）随默认构建产出，依赖 `src/ai_service` 源码、spec、入口脚本与 `pyproject.toml`，产物变化才重打包；Debug 不打包。显式目标 `ai_service_package_pyinstaller` 与兼容别名 `ai_service_package` 保留；缺少 `.venv/Scripts/python.exe` 时跳过。产物与 `build/pyinstaller` 工作目录登记到 `ADDITIONAL_CLEAN_FILES`。
- 验证：PyInstaller 6.22.3 + Python 3.13 单文件构建成功，`--mock` 下 `/health` 与 `/shutdown` 冒烟通过；目录模式阶段已验证 WebSocket 流式回复（含 `emotion`/`done`）、人格资源加载与 `logs/` 落盘，打包内容一致。

## 2026-12-06 打包工具收敛与单文件产物确认

双轨方案落地后，用户确认删除 Nuitka，并把 PyInstaller 产物改为单文件：Release 构建在 `<仓库>/build/` 下产出 `pet.exe`、`platform.exe`、`ai_service.exe` 三件，不再有嵌套目录。

- 脚本只保留 `packaging/build_ai_service_pyinstaller.ps1`，默认使用项目 `.venv/Scripts/python.exe`；`packaging/build_ai_service_nuitka.ps1` 已删除。
- 依赖下载与安装都在项目 `.venv` 内完成：脚本用同一解释器的 pip 检查并补齐 `.[packaging]`，不调用系统 Python，也不再引入会自行下载编译器的工具。
- CMake 在 Release 默认构建中通过 `ai_service_exe` 目标产出 `ai_service.exe`（依赖源码与打包配置，产物变化才重打包）；Debug 不打包。显式目标 `ai_service_package_pyinstaller` 与兼容别名 `ai_service_package` 保留。
- platform 以与 pet 相同的方式托管服务：从 `platform.exe` 同目录拉起 `ai_service.exe`，挂进 Job Object，退出走 `/shutdown` + 5 秒兜底。
- 打包依赖只在 `packaging` extra：`pyinstaller>=6.11,<7`；Nuitka 已从依赖中移除。
- 单文件代价：启动先解压到 `%TEMP%`（首启约 1–2 秒），部分杀软可能拦截首次运行；目录模式启动更快，但产物是文件夹而非三个并列 exe。

## 2026-12-07 platform 设置与桌宠菜单确认

- 设置持久化为单一 `settings.conf`，放在 `platform.exe` 同目录（构建根目录），不再写 `%LOCALAPPDATA%\DesktopPet\config.toml` / `platform.json`；`[model]` / `[logging]` 供服务读取，`[platform]` 存 `pet` 与 `pets`。
- platform 拉起服务时追加 `--config "<platform.exe 目录>\settings.conf"`（单文件产物、venv、py 三条路径一致）；ai_service 允许并忽略 `[platform]` 顶层段，其余未知字段仍报错。
- 首次启动 `settings.conf` 不存在时，从旧 `config.toml` 与 `platform.json` 迁移，旧文件保留不删。
- 桌宠输出与历史拆成两个气泡：输出气泡只保留最后一次回复；历史大气泡显示 `我：` / `<桌宠名>：`。双击某个气泡只隐藏该气泡，右键桌宠菜单可分别显示/隐藏两个气泡，另有 `隐藏全部气泡`；30 秒无交互且输入框为空时自动收起并恢复游走。历史仅本次运行内保存。
- DeepSeek 默认地址改为官方 `https://api.deepseek.com`；旧 `/v1` 与尾斜杠仍识别为 DeepSeek。platform 启动时把旧 `deepseek-chat` / `deepseek-v4-flash` 迁移为 `deepseek-flash`，`deepseek-reasoner` 迁移为 `deepseek-v4-pro`，并原子写回 `config.toml`；失败只记 Warning。
