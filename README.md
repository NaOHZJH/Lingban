# AI 桌宠后端服务

Python 3.13 + FastAPI 服务骨架：可独立启动、检查骨架健康状态并正常退出。已实现集中配置加载与路径管理；WebSocket、会话、模型调用和 Sidecar 集成尚未实现。

技术选型见 [docs/AI服务端技术约束.md](docs/AI服务端技术约束.md)，实施进度见 [docs/python-service-bootstrap.md](docs/python-service-bootstrap.md)。

## 环境与安装

以下命令适用于 Windows PowerShell，均在仓库根目录执行。开发使用 Python 3.13，已验证版本为 3.13.5。安装依赖需要访问可用的 Python 包索引；启动前需要按下文“配置与路径”准备配置文件。

首次安装（无需激活虚拟环境）：

```powershell
py -3.13 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -e .
```

已有 `.venv` 时可跳过创建步骤。虚拟环境只存在于本机，不纳入版本控制。若系统没有 `py` 命令，可在确认 `python --version` 为 3.13 后使用 `python -m venv .venv`。

依赖版本约束在 `pyproject.toml` 中声明，使用 setuptools 构建、pip 安装。`-e` 为可编辑安装，修改源码后重启服务即可生效；依赖声明变化后需重新安装。当前未锁定全部依赖版本，安装结果可能随时间变化。

## 开发调试启动

必须显式指定端口，服务固定监听 `127.0.0.1`：

```powershell
.\.venv\Scripts\python.exe -m ai_service --port 8000
```

- 缺少 `--port`、端口不是整数或超出 1–65535：argparse 输出错误并以状态码 2 退出。
- 端口被占用或启动初始化失败：uvicorn 输出错误并以非零状态码退出。
- 按 Ctrl+C 正常退出，生命周期清理执行并释放端口。

`8000` 仅为示例，可替换成其他空闲端口。当前没有默认端口，也没有 `--host` 或自动重载参数；日志直接输出到终端。服务启动后保持该终端运行，在另一个终端执行健康检查。

查看参数帮助：

```powershell
.\.venv\Scripts\python.exe -m ai_service --help
```

如果希望使用简短的 `python` 命令，可先执行 `.\.venv\Scripts\Activate.ps1`。若 PowerShell 阻止激活脚本，直接使用上面的完整解释器路径即可，无需修改执行策略。

这一启动方式仅用于开发调试；正式应用中后端进程只由 Tauri 2 客户端通过 Sidecar 启动。

## 健康检查

```powershell
curl.exe -i http://127.0.0.1:8000/health
```

- 骨架就绪：`200`，响应体 `{"status":"ok"}`。
- 应用未就绪时返回 `503`；正常服务器会等待 lifespan 启动完成后再接收请求。

该检查表示配置与目录初始化完成，不代表模型服务可用。

FastAPI 接口文档位于 `http://127.0.0.1:8000/docs`，当前只有健康检查接口。若启动时使用其他端口，相应替换访问地址中的端口。应用启动时将就绪状态设为真，退出时在生命周期清理中复位。

## 测试

```powershell
.\.venv\Scripts\python.exe -m unittest discover -s tests -v
.\.venv\Scripts\python.exe -m pip check
```

测试覆盖：应用创建后未就绪、未就绪时 `/health` 返回 503、lifespan 就绪与清理、非法启动参数非零退出（通过 `python -m ai_service` 子进程验证）。

当前 13 项测试已通过；另外已验证真实 HTTP 健康检查、端口占用时非零退出、Uvicorn 正常关闭及端口释放。交互终端的实际 Ctrl+C 键盘操作仍待手动验证，详细记录见工作清单。

## 常见问题

| 现象 | 处理方式 |
| --- | --- |
| 提示找不到 `ai_service` 或依赖 | 使用项目 `.venv` 的解释器，重新执行 `-m pip install -e .` |
| 提示必须提供 `--port` | 启动时显式指定端口，例如 `--port 8000` |
| 端口已被占用 | 更换空闲端口，并同步修改健康检查地址 |
| 健康检查连接失败 | 检查服务终端是否已退出或报错，确认访问端口与启动参数一致 |
| 修改源码后行为未变化 | 当前不自动重载，停止服务后重新启动 |

## 目录结构

```text
src/ai_service/
  __init__.py
  __main__.py   # 开发命令行入口
  app.py        # 应用工厂、生命周期、健康检查
tests/
  test_app.py   # 健康检查及生命周期
  test_cli.py   # 启动参数与退出码
docs/          # 技术约束、协议草案与实施清单
pyproject.toml
AGENTS.md      # 项目执行约定
```

## 当前边界

不包含 WebSocket、会话、模型调用和 Sidecar；不为后续功能预建空模块。协议草案中的待确认项不作为已确认决定。

后续按通信协议、会话管理和异步模型接口逐步补充实现，并同步更新本 README 的启动参数、配置说明和验证方法。正式交付计划使用 PyInstaller onedir，由 Tauri 2 Sidecar 启动；当前尚无打包产物或集成启动命令。

## 相关文档

- [AI 服务端技术约束](docs/AI服务端技术约束.md)：已确认的技术选择与职责边界。
- [Python 服务骨架工作清单](docs/python-service-bootstrap.md)：前三项工作及验证记录。
- [通信协议草案](docs/communication-protocol.md)：消息类型、请求生命周期和错误语义。
- [会话数据结构草案](docs/session-data-model.md)：会话、请求状态和上下文规则。
- [7 天开发工作流程](docs/AI电子桌宠7天工作流程.md)：完整产品计划，客户端任务不属于 AI 服务开发范围。

## 配置与路径（2026-11-29）

当前启动必须提供有效的 TOML 配置。Windows 默认读取
`%LOCALAPPDATA%\DesktopPet\config.toml`，日志目录为同级 `logs`，持久化数据目录为同级 `data`。
先将仓库的 `config.example.toml` 复制到该位置，再填写模型地址、模型名和密钥。
示例中的地址和密钥只是占位值，不能用于真实模型调用。

可用 `--data-dir <绝对路径>` 覆盖用户数据根目录（同时改变默认配置位置）；
`--config <绝对路径>` 只覆盖配置文件位置。现有 `--port` 仍必填。
不支持相对路径、自动生成配置、配置写回或热更新。

`[model]` 必填 `base_url`、`model`；
`api_key`（明文密钥）与 `api_key_env`（环境变量名）必须且只能提供一项。
`timeout_seconds` 默认 60，必须为有限正数。
`[logging].level` 默认 INFO，支持 DEBUG、INFO、WARNING、ERROR、CRITICAL。
配置未知字段、语法错误、缺失或无效字段、密钥缺失会导致启动失败。
日志和数据目录自动创建并检查可写性；配置对象的 repr 与校验错误不输出密钥。

当前健康检查表示配置和目录初始化完成，不验证模型服务可用性。
日志仍输出到终端，日志目录仅预备，尚未实现文件日志；模型调用、WebSocket、会话和打包仍未实现。
只读资源路径定位到包内 resources，尚无资源或 PyInstaller 打包验收。
