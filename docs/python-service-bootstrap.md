# Python 服务骨架工作清单

范围：开发环境、最小代码目录、启动入口与生命周期，以及 WebSocket、内存会话和 mock 模型的骨架实现。目标是可独立启动、检查健康状态、通过模拟客户端完成流式对话与取消的后端服务。

状态说明：`[x]` 已完成；`[ ]` 尚有待验证内容。已安装依赖并完成下述自动验证。

## 1. 开发环境

- [x] 确认当前 Python 为 3.13（2026-11-29 复验为 3.13.18）。
- [x] 在仓库创建 `.venv` 虚拟环境。
- [x] 检查现有 `.gitignore` 已排除虚拟环境、缓存、日志和本地密钥配置。
- [x] 确定依赖管理方式：`venv + pip`，`pyproject.toml` 使用 setuptools 构建，声明项目元数据、Python 版本和依赖。
- [x] 确定 ASGI 启动工具：Uvicorn；业务框架使用已确认的 FastAPI。
- [x] 在项目虚拟环境执行 `pip install -e ".[dev]"`；2026-11-29 复验为 FastAPI 0.165.0、Uvicorn 0.55.0、platformdirs 4.14.9、httpx 0.29.0、websockets 16.1.1，`pip check` 通过。版本范围见 `pyproject.toml`，当前未锁定全部传递依赖。

验收：虚拟环境使用 Python 3.13，依赖可以按文档重新安装。新增工具选择仅作为骨架实现细节，不改写已有技术约束。

## 2. 最小代码目录

已创建实际需要的最小目录：

```text
src/ai_service/
  __init__.py
  __main__.py       # 开发命令行入口
  app.py            # 应用工厂、生命周期、健康检查
tests/
  test_app.py       # 应用与生命周期
  test_cli.py       # 命令行参数校验
pyproject.toml
README.md
```

- [x] 设置包发现（src 布局）和 Python 版本要求（`>=3.13`）。
- [x] 提供应用工厂 `create_app()`，导入模块不启动服务。
- [x] 编写安装、启动、健康检查和退出说明。

验收：安装项目后可导入应用，可通过 `python -m ai_service` 调用入口。

## 3. 启动入口与生命周期

- [x] 定义开发启动参数：`--port` 必填，直接调用 `python -m ai_service` 校验用 `sys.exit(2)`；固定绑定 `127.0.0.1`，不作为正式连接方案。
- [x] 创建 FastAPI 应用，通过 lifespan 管理 `app.state.ready`，退出时清除。
- [x] 添加 `GET /health`，仅报告骨架初始化状态：未就绪返回 503，就绪返回 200 `{"status":"ok"}`，不声称配置或模型已就绪。
- [x] 参数非法（缺少 `--port`、非整数、超出 1–65535）以状态码 2 退出；启动失败（端口占用、lifespan 初始化异常）由 uvicorn 以非零状态码退出，并输出错误。
- [x] 生命周期清理在 lifespan 的 `finally` 中执行，单元测试覆盖 ready 状态复位；已接入在途请求取消、后台任务等待与会话清理。
- [x] 验证非法启动参数、端口占用时非零退出及真实 HTTP 健康检查；通过 Uvicorn 正常关闭流程验证 ready 清除与端口释放。
- [ ] 在交互终端手动验证 Ctrl+C 退出；已通过 SIGINT 信号验证退出码 0、端口可复用，但尚未覆盖真实键盘操作。

验收：命令行启动成功，健康检查返回成功；退出后端口释放，无遗留服务进程。

## 复验步骤

1. 激活 `.venv`，执行 `python -m pip install --upgrade pip` 和 `pip install -e ".[dev]"`，记录实际解析到的 FastAPI、Uvicorn、platformdirs、httpx、websockets 版本。
2. `python -m unittest discover -s tests -v`：覆盖配置与路径、协议解析、会话与历史、WebSocket 流式回复/取消/忙碌/重复/超时/断线、健康检查与生命周期、非法参数非零退出。
3. `python -m ai_service` 与 `python -m ai_service --port 70000`，确认状态码为 2。
4. `python -m ai_service --port 8000`，访问 `http://127.0.0.1:8000/health` 得到 200；用 `tools/mock_client.py` 完成一轮流式回复和一次取消；Ctrl+C/SIGINT 退出后确认端口释放、进程退出。
5. 占用同一端口后再次启动，确认非零退出和可理解的错误输出。

## 后续边界

配置加载、WebSocket、内存会话和 mock 模型接口已实现；真实模型接入（OpenAI 兼容接口）、文件日志与情绪输出已实现。持久化、PyInstaller 打包和客户端进程集成在后续步骤实施。正式监听和鉴权、后端进程参数和就绪通知仍待确认。正式应用仅由 C++ 客户端启动后端。

## 当前执行结果

2026-11-28：Claude Code 在沙箱外完成代码与文档落地。主代理安装依赖并验证：5 项 unittest 通过；真实 HTTP `/health` 返回 200；端口占用时 CLI 非零退出；Uvicorn 正常关闭后清除就绪状态并释放端口；`pip check` 通过。尚未手动验证交互终端 Ctrl+C，也未验证尚不存在的配置或模型初始化失败。当时尚未提交；骨架与验证记录后续已分别提交为 79f4688、d9a3ae6。

## 2026-11-29 后续进展

配置与路径管理已实现，当前规则见 README 的“配置与路径”及技术约束中的确认记录，取代上述对应待实现状态。通信协议与会话结构 v0.1 已确认。

## 2026-11-29 WebSocket 与服务骨架扩展

- 实现协议解析与错误帧、内存会话与历史裁剪、连接/请求注册与取消、异步 mock LLM、固定人格资源和 `/ws` 端点。
- 当前 52 项测试及 `pip check` 通过。
- 真实进程冒烟：uvicorn 启动、HTTP 健康检查 200、模拟客户端完成流式回复和取消；SIGINT 退出码 0、端口可复用。
- 仍未接入真实模型、持久化、文件日志、PyInstaller 和 Sidecar；交互终端 Ctrl+C 仍待手动验证。

## 2026-11-30 真实模型接入（OpenAI 兼容接口）

- 新增 `openai>=1.40,<2` 运行时依赖，实测安装 1.109.1。
- 新增 `src/ai_service/llm/openai_compat.py`：`OpenAICompatibleLLM` 实现 `AsyncLLM` 协议，通过 `AsyncOpenAI` 异步流式调用（`stream=True`），把上游 HTTP 状态码映射为协议错误码（429→`RATE_LIMITED`，401/403/404/5xx→`MODEL_UNAVAILABLE`，其余 4xx→`INTERNAL_ERROR`），超时/连接异常分别映射 `MODEL_TIMEOUT`/`MODEL_UNAVAILABLE`；`max_retries=0` 关闭隐式重试。
- `create_app` 默认构建真实模型；`python -m ai_service --mock` 改回内置 MockLLM，保留离线调试与无密钥开发流程。
- 异步、流式、超时、取消均已满足技术约束：`AsyncOpenAI` 严格异步；总时长由既有 `asyncio.timeout` 约束；任务取消通过 `_run_request` 的 `asyncio.CancelledError` 传播并在 `finally` 关闭上游流。
- 情绪本步不接入：真实模型仅产出文本，情绪沿用“缺失即 `neutral`”，结构化情绪输出留待情绪模块。
- 当前 57 项测试及 `pip check` 通过；新增测试用 `httpx.MockTransport` 无网络覆盖流式解析、空 choices/delta、状态码与超时/连接错误映射。真实进程冒烟验证 `--mock` 启动、健康检查与流式回复；真实模型端点已由用户用有效密钥联调通过（2026-11-30）。

## 2026-11-30 文件日志与请求记录

- 新增 `src/ai_service/logging_setup.py`：`configure_logging` 给 `ai_service` logger 挂滚动文件 handler（`logs/ai_service.log`，5MB×3），新建 `ai_service.request` logger（`propagate=False`）写结构化请求记录到 `logs/requests.jsonl`；`close_logging` 在生命周期退出时关闭并移除 handler；`request_log` 写一行 JSON 元数据。
- `app.py` lifespan 启动时 `configure_logging`、退出时 `close_logging`，替换原先内联的 `setLevel`。
- 请求记录字段：`session_id`、`request_id`、`status`、`error_code`、`duration_ms`、`input_chars`、`usage`，不含对话正文。`LLMChunk` 新增 `usage` 字段；`openai_compat.py` 以 `stream_options={"include_usage": True}` 捕获 token 用量并清洗为三个稳定字段。
- 不新增配置字段，复用 `[logging].level`；滚动策略为固定默认。
- 当前 63 项测试及 `pip check` 通过；冒烟验证 `--mock` 下完成/取消各产生一条请求记录、应用事件写入 `ai_service.log`、记录不含正文。

## 2026-11-30 情绪输出（结构化标记 + 规则兜底）

- 采用方案 A：真实模型在回复末尾输出 `[emotion:<neutral|happy|sad|curious>]` 标记。新增 `src/ai_service/llm/emotion.py`：`parse_emotion_marker` 解析并剥离末尾标记，`classify_emotion` 提供规则兜底（自 `MockLLM._emotion` 抽取）。
- `openai_compat.py` 的 `stream()` 做尾缓冲（末 32 字符暂扣），流结束后解析标记、剥离并补发干净文本，再 yield 情绪块；无合法标记时用 `classify_emotion(用户输入)` 兜底。
- 情绪来源差异全部收敛在 LLM 适配层，统一通过 `LLMChunk.emotion` 交付；`ws.py` 与协议层零改动。
- `MockLLM` 改为复用 `classify_emotion`；人格 `default.md` 追加情绪标记输出指令。
- 当前 95 项测试及 `pip check` 通过；新增标记解析/规则分类单测与尾缓冲/兜底/跨边界 MockTransport 测试。

## 2026-12-01 上下文预算（L1）

- 新增 `src/ai_service/core/context.py`：`estimate_tokens`（CJK 1.5、其余 0.25，向上取整）、`ContextBudget`（`context_window − max_output_tokens − 512`）、`assemble_context`（人格 + 最近整轮历史 + 当前输入，整轮从新到旧保留）、`minimal_input_tokens` 与 `InputTooLarge`。
- 配置新增 `[model].context_window`（默认 32768，≥4096）与 `max_output_tokens`（默认 1024，≥1），要求差值 ≥1536；`config.example.toml` 与 README 同步。
- `ws.py`：请求创建前做最小预算检查，超预算返回消息级 `INVALID_INPUT` 且不创建会话；生成任务改用 `assemble_context`；请求记录新增 `prompt_tokens_estimated`。
- `openai_compat.py`：调用携带 `max_tokens = max_output_tokens`。
- 删除 `core/persona.py::build_messages`（由 `assemble_context` 取代），相应测试迁移至 `tests/test_context.py`。
- 当前 118 项测试及 `pip check` 通过；覆盖估算、整轮裁剪、成对保持、边界、超预算拒绝与请求记录字段。

## 2026-12-02 关闭端点（POST /shutdown）

- 与客户端约定：父进程退出前 `POST /shutdown`，等待 5 秒；超时由客户端 `TerminateProcess` 强制结束。
- `app.py` 新增 `POST /shutdown`：带 `Origin` 头返回 403；未就绪或无关闭回调返回 503；成功返回 200 `{"status":"shutting_down"}` 后由 uvicorn 执行 lifespan 清理并退出。
- `__main__.py` 改用显式 `uvicorn.Config` + `uvicorn.Server`，向 `app.state.request_shutdown` 注入 `server.should_exit` 置位回调；SIGINT 行为不变。
- 关闭阶段等待在途任务上限由 5 秒改为 1.5 秒（最坏 3 秒），为客户端 5 秒窗口留余量。
- 新增 `tests/test_shutdown.py`（成功、Origin 拒绝、无回调、未就绪、GET 405）。
- 当前 123 项测试及 `pip check` 通过；冒烟验证：带 Origin 的 POST 返回 403 且进程存活；正常关闭（含在途请求）约 0.3 秒退出、退出码 0、端口释放；SIGINT 退出码 0。

## 2026-12-06 人格切换接口（HTTP）

- 新增本机 HTTP 控制面接口：`GET /persona` 查询当前人格，`POST /persona` 运行时切换人格；两者均不改变 WebSocket 协议 v0.1，也不属于 WebSocket 消息协议。
- 查询：服务就绪返回 `200` `{"persona_id","persona_version"}`；未就绪返回 `503`。
- 切换请求体为 JSON 对象，必须且只能包含 `id`、`version`、`system_prompt`，三者均为字符串。`id` / `version` 匹配 `^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$` 且不含控制字符；`system_prompt` 去除首尾空白后非空、不含 NUL、有效 UTF-8、不超过 256 KiB，并通过现有 `ContextBudget` 校验（能放入上下文）；整个请求体上限 512 KiB。
- 错误处理：带 `Origin` 返回 `403`；未就绪 `503`；有在途对话请求 `409`；请求体超过 512 KiB `413`；JSON/字段/格式非法 `400`；提示词超出上下文预算 `422`。
- 成功返回 `200` `{"status":"ok","persona_id","persona_version","sessions_cleared"}`；清空全部内存会话并更新会话存储的人格，新会话与现有 WebSocket 连接的下一条 `user_message` 使用新人格。
- 人格仅对当前服务进程有效，服务重启后恢复内置“灵伴”人格；本次不做持久化。
- 安全门：`app.state.control_enabled` 默认 `False`，仅在 `python -m ai_service` 的 `__main__.py` 中设为 `True`；未启用时 `GET/POST /persona` 返回 `503`。因此与 `/shutdown` 类似，仅通过 `python -m ai_service` 启动时可用，外部 uvicorn 直接加载 `ai_service.app:app` 时不可用。
- 当前 137 项 Python 测试通过；新增 `tests/test_persona_switch.py`（11 项）及 `tests/test_sessions.py` 中 3 项人格/会话测试。冒烟验证：`python -m ai_service --mock` 启动后 GET 返回内置人格，POST 切换返回 200，再次 GET 返回新人格，`/shutdown` 正常退出。
