# Python 服务骨架工作清单

范围：开发环境、最小代码目录、启动入口与生命周期。目标是可独立启动、检查健康状态并正常退出的 FastAPI 空服务。

状态说明：`[x]` 已完成；`[ ]` 尚有待验证内容。已安装依赖并完成下述自动验证。

## 1. 开发环境

- [x] 确认当前 Python 为 3.13.5。
- [x] 在仓库创建 `.venv` 虚拟环境。
- [x] 检查现有 `.gitignore` 已排除虚拟环境、缓存、日志和本地密钥配置。
- [x] 确定依赖管理方式：`venv + pip`，`pyproject.toml` 使用 setuptools 构建，声明项目元数据、Python 版本和依赖。
- [x] 确定 ASGI 启动工具：Uvicorn；业务框架使用已确认的 FastAPI。
- [x] 在项目虚拟环境执行 `pip install -e .`；实际版本为 FastAPI 0.165.0、Uvicorn 0.54.0，`pip check` 通过。版本范围见 `pyproject.toml`，当前未锁定全部传递依赖。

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
- [x] 生命周期清理在 lifespan 的 `finally` 中执行，单元测试覆盖 ready 状态复位；后续加入业务任务时再接入取消及资源释放。
- [x] 验证非法启动参数、端口占用时非零退出及真实 HTTP 健康检查；通过 Uvicorn 正常关闭流程验证 ready 清除与端口释放。
- [ ] 在交互终端手动验证 Ctrl+C 退出；自动验证没有覆盖实际键盘信号。

验收：命令行启动成功，健康检查返回成功；退出后端口释放，无遗留服务进程。

## 复验步骤

1. 激活 `.venv`，执行 `python -m pip install --upgrade pip` 和 `pip install -e .`，记录实际解析到的 FastAPI、Uvicorn 版本。
2. `python -m unittest discover -s tests -v`：覆盖应用创建后未就绪、未就绪时 `/health` 返回 503、lifespan 就绪与清理、非法参数子进程非零退出。
3. `python -m ai_service` 与 `python -m ai_service --port 70000`，确认状态码为 2。
4. `python -m ai_service --port 8000`，访问 `http://127.0.0.1:8000/health` 得到 200；Ctrl+C 退出后确认端口释放、进程退出。
5. 占用同一端口后再次启动，确认非零退出和可理解的错误输出。

## 后续边界

配置加载、WebSocket、会话和模型接口在后续步骤实施。配置格式及路径、正式监听和鉴权、Sidecar 参数和就绪通知仍待确认。正式应用仅由 Sidecar 启动后端。

## 当前执行结果

2026-11-28：Claude Code 在沙箱外完成代码与文档落地。主代理安装依赖并验证：5 项 unittest 通过；真实 HTTP `/health` 返回 200；端口占用时 CLI 非零退出；Uvicorn 正常关闭后清除就绪状态并释放端口；`pip check` 通过。尚未手动验证交互终端 Ctrl+C，也未验证尚不存在的配置或模型初始化失败。当时尚未提交；骨架与验证记录后续已分别提交为 79f4688、d9a3ae6。

## 2026-11-29 后续进展

配置与路径管理已实现，当前规则见 README 的“配置与路径”及技术约束中的确认记录，取代上述对应待实现状态。13 项测试及 pip check 通过。交互终端 Ctrl+C 和正式 Sidecar 集成仍待验证。
