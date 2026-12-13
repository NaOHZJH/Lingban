# Lingban Tauri 客户端

灵伴客户端使用 Tauri 2、Rust、Svelte 5、TypeScript 和 Vite。开发分支为 `dev/tauri2`，C++ 客户端保留在 `main`。

## 首次运行

需要 Node.js 22、Rust stable 和 Python 3.13。Windows 10+ 需要 MSVC 和 WebView2，macOS 12+ 需要 Xcode 命令行工具。已有项目虚拟环境且打包依赖齐全时可跳过环境创建。

在仓库根目录用 PowerShell 初始化 Windows 环境。

```powershell
py -3.13 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -e ".[packaging]"
```

macOS 在仓库根目录执行以下命令。

```bash
python3.13 -m venv .venv
.venv/bin/python -m pip install -e ".[packaging]"
```

两个平台共用以下开发命令。

```bash
cd tauri
npm ci
npm run sidecar
npm run tauri dev
```

`npm run sidecar` 通过仓库的 `.venv` 运行 PyInstaller，按 `rustc --print host-tuple` 命名本机产物。Windows 产物为 `src-tauri/binaries/ai_service-<triple>.exe`，macOS 产物无扩展名。首次构建、切换主机架构、缺少二进制或 Python 服务变更后都要重新运行该命令。先退出正在运行的客户端，避免 Windows 文件占用。

## Phase 0 验收范围

| 功能 | 验收条件 |
| --- | --- |
| 构建 | Windows 与 macOS 共用打包入口，调试构建包含匹配架构的 sidecar |
| 窗口 | 透明置顶的 `pet` 窗口能加载默认角色并播放 idle 动画 |
| 生命周期 | 服务就绪后关窗和启动中关窗均无服务残留，Windows 主程序崩溃时 Job Object 回收整组进程 |
| 故障恢复 | 服务意外退出可恢复，连续失败有上限，退出中不会重新启动 |
| 单实例 | 重复启动唤起原有桌宠，第二个客户端退出，原服务保持不变 |

调试构建在用户数据目录缺少 `settings.conf` 时生成 `dev-settings.conf` 并使用 `--mock`。正式构建缺少配置时报告失败。数据目录为 Windows 的 `%LOCALAPPDATA%\Lingban` 或 macOS 的 `~/Library/Application Support/Lingban`。

Rust 为每次启动选择本机空闲端口，启动后在 20 秒内轮询 `/health`。前端可使用 `service_status` 获取快照并监听 `service-status`。状态包括 `starting`、`ready`、`restarting`、`failed`、`stopped`，只有 `ready` 表示可以连接。控制面调用由 Rust 负责。

- 服务退出或探活超时后，分别等待 1、2、4 秒，最多连续重启 3 次。单次运行满 60 秒后重置次数。无法准备配置或创建进程时直接报告失败。
- 当前关闭最后一个窗口会退出应用。退出时取消重启等待，向仍在运行的服务发送 `POST /shutdown`。若服务尚未监听，在 5 秒期限内重试。超时后结束整个进程组。托盘隐藏行为留给后续阶段。

## 回归验证

以下命令在 `tauri/` 中运行。

```bash
npm run check
npm run build
cargo test --locked --manifest-path src-tauri/Cargo.toml --lib
npm run tauri -- build --debug --no-bundle
```

Windows 请先退出其他灵伴实例，在 PowerShell 7 中运行以下脚本。脚本复制调试产物到独立目录，使用模拟配置，故意中断测试进程并检查恢复与回收，结束时清理临时目录。

```powershell
.\scripts\test-lifecycle.ps1
```

macOS 可在隔离的调试环境中两次运行 `src-tauri/target/debug/lingban` 验证单实例。通过 `pgrep -fl ai_service` 区分 PyInstaller 引导进程和工作进程，按上表检查启动、重复启动、服务意外退出和两种关窗时机。重启期间退出后，确认没有新增或残留的服务进程。

下一阶段集中实现拖拽、点击穿透和动作切换。Rust WebSocket 对话接入继续遵循[通信协议 v0.1](../docs/communication-protocol.md)。
