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

`npm run sidecar` 通过仓库的 `.venv` 运行 PyInstaller，按 `rustc --print host-tuple` 命名本机产物。Windows 产物为 `src-tauri/binaries/ai_service-<triple>.exe`，macOS 产物无扩展名。首次构建、切换主机架构或缺少二进制时都要运行该命令，Tauri 构建脚本仍会检查 externalBin。先退出正在运行的客户端，避免 Windows 文件占用。

## 开发服务启动

默认执行 `npm run tauri dev` 时，Rust 使用仓库 `.venv` 中的 Python 从 `src/` 启动 `-E -s -m ai_service`。修改 Python 源码后重启开发客户端即可加载。若找不到项目解释器或服务入口，回退到单文件。若虚拟环境依赖不全，请先按上面的安装步骤补齐依赖。

`tauri build` 产物（包括 `--debug --no-bundle`）始终使用 PyInstaller 单文件。修改 Python 后，在验证单文件或打包前重新执行 `npm run sidecar`。要在开发模式下临时验证单文件，可在 tauri 目录执行以下命令。

macOS

```bash
LINGBAN_DEV_SIDECAR=packaged npm run tauri dev
```

Windows PowerShell

```powershell
$env:LINGBAN_DEV_SIDECAR = 'packaged'
try { npm run tauri dev } finally { Remove-Item Env:LINGBAN_DEV_SIDECAR }
```

两条路径都由 Rust supervisor 负责端口选择、配置、探活、重启和退出。调试日志中的健康检查耗时从子进程创建后算到首次成功探活，不含客户端初始化或故障退避。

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
- 当前关闭桌宠窗口会退出应用，关闭辅助窗口仅隐藏对应窗口。退出时取消重启等待，向仍在运行的服务发送 `POST /shutdown`。若服务尚未监听，在 5 秒期限内重试。超时后结束整个进程组。托盘隐藏行为留给后续阶段。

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

默认使用 fish 测试素材。右键选择“角色设置（原型）”可切换角色。PNG 和 Live2D 的接入方法及验收范围见[双渲染器计划](../docs/dual-renderer.md)。单击切换动作，拖动移动，双击打开对话，右键打开菜单。参见 [macOS 验收记录](../docs/phase0-macos.md)。Rust WebSocket 对话遵循[通信协议 v0.1](../docs/communication-protocol.md)。
