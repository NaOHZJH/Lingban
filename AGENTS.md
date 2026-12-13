# 灵伴（Lingban）项目执行约定

本文件是仓库内的执行约定，适用于所有在本仓库工作的代理与开发者。开始任务前先阅读本文件；涉及 Tauri 重写时，同时阅读仓库外的 `../claude_cache/Tauri_plan.md`。

## 1. 项目现状与分支模型

灵伴是 Windows/macOS 桌面 AI 桌宠。当前仓库同时存在两条客户端路线：

| 分支 | 内容 | 规则 |
| --- | --- | --- |
| `main` | 现有 C++ 客户端（`src/client`、`src/pet`、`src/platform`、CMake、third_party） | 保留为回退与参考实现；不要从 Tauri 分支删除或改写它 |
| `dev/tauri2` | Tauri 2 重写分支；C++ 客户端已移除 | 当前主要开发分支；验收后升为长期 `tauri` 分支 |

重要约束：

- Tauri 分支不合并进 `main`；`main` 永久保留 C++ 客户端。
- 需要查阅 C++ 实现时，从 `main` 或历史提交读取，不要把它们重新带回 Tauri 分支。
- 架构调整、协议变更、跨分支合并方式等重大决定，先更新计划或单独确认，不要仅凭推断实施。

## 2. 技术栈与目录

Tauri 客户端：

- Tauri 2 + Rust；
- Svelte 5 + Vite + TypeScript（SPA，不使用 SvelteKit SSR）；
- 透明桌宠窗口、Canvas 动画；
- Rust 侧 WebSocket 与 `ai_service` sidecar supervisor。

Python 服务：

- Python 3.13、FastAPI、uvicorn、OpenAI 兼容接口；
- 通信协议 v0.1（`docs/communication-protocol.md`）；
- 作为 Tauri sidecar 运行，源码与测试保持不变。

主要目录：

```text
src/ai_service/          Python AI 服务与测试
assets/default/          默认角色素材（Tauri 分支）
tauri/                   Tauri 2 客户端
  src/                   Svelte 前端
  src-tauri/             Rust 后端与 Tauri 配置
  scripts/               sidecar 构建脚本
packaging/               PyInstaller 配置与入口
docs/                    协议、技术约束、工作清单
```

## 3. 环境与常用命令

目标环境：

- macOS 12.0+，优先 Apple Silicon；
- Windows 10+，WebView2；
- Node.js 22（根目录 `.nvmrc`）；
- Rust stable；
- Python 3.13 + 项目 `.venv`。

各平台每个功能都要同步验证，不得把 Windows 留到发布前集中处理。

macOS 常用命令：

```bash
# 终端若找不到 cargo
source "$HOME/.cargo/env"

# Node 22
nvm use

# 安装前端依赖
cd tauri
npm install

# 构建/更新 PyInstaller sidecar（产物在 binaries/，已被忽略）
npm run sidecar

# 开发运行
npm run tauri dev

# 前端检查与构建
npm run check
npm run build

# Rust 构建 / 无打包构建
cargo build --manifest-path src-tauri/Cargo.toml
npm run tauri -- build --debug --no-bundle
```

Python 基线：

```bash
.venv/bin/python -m unittest discover -s src/ai_service/tests
.venv/bin/python -m pip check
```

当前 Python 基线为 138 项测试通过。提交涉及 Python 服务的改动前必须重跑。

C++ 构建与 7 组 CTest 只属于 `main`，不在 `dev/tauri2` 上运行。

## 4. 技术约束（必须遵守）

1. **协议 v0.1 不变**：消息类型、字段、`seq`、取消/超时语义以 `docs/communication-protocol.md` 为准；变更协议必须单独确认。
2. **服务端约束**：遵循 `docs/AI服务端技术约束.md`；文档中列为仍待确认的内容不得当作已确认决定。
3. **WebSocket 在 Rust 侧**：Python 服务拒绝带 `Origin` 的握手；前端不得直接 `new WebSocket()`，也不要用 WebView `fetch` 调用 `/persona`、`/shutdown` 等控制面。
4. **sidecar 只由 Rust 管理**：不要向 WebView 暴露 `shell:allow-execute`/`shell:allow-spawn`；启动、健康检查、退出清理都在 Rust supervisor 中完成。
5. **配置格式不变**：`settings.conf`、`card.conf`、`behavior.conf`、`persona.md` 的文件格式保持兼容。
6. **用户数据目录**：`Lingban`；macOS `~/Library/Application Support/Lingban`，Windows `%LOCALAPPDATA%\Lingban`。首次启动按计划迁移旧 `DesktopPet` 配置。
7. **默认素材**：位于 `assets/default/`；用户可添加其他角色目录。
8. **端口发现**：supervisor 直接提供端口；保留 `8000–8010` 扫描作为回退（独立开发/端口未知）。
9. **托盘行为（目标，尚未实现）**：关闭窗口只隐藏，只有托盘“退出”才结束应用；桌宠 Esc 只收起输入框/气泡。
10. **平台范围**：macOS 12.0+、Windows 10+；不考虑 Windows 8。
11. **签名**：不做正式签名/公证，也不做 Windows 代码签名；不要添加签名身份或 App Store 配置。
12. **不做共享内存**：当前不将 WebSocket 传输替换为共享内存；相关讨论只作为规划，不落地到代码。

## 5. 代码与配置约定

- 保持修改范围最小；不要顺带重构无关模块、重排文件或修改用户未要求的行为。
- 不要删除或改写用户在 `main` 上的 C++ 客户端。
- 不要提交以下生成物或本地文件：
  - `node_modules/`、`dist/`；
  - `tauri/src-tauri/target/`；
  - `tauri/src-tauri/binaries/`（由 `npm run sidecar` 生成）；
  - `build/`、`build/sidecar-*`；
  - `dev-settings.conf`、API Key、日志与用户数据。
- sidecar 二进制通过脚本生成，不纳入版本控制；缺少时提示运行 `npm run sidecar`。
- 前端事件/命令类型优先写在 `tauri/src/lib/` 下；避免在多个组件中重复拼装协议字段。
- Rust 与前端之间的状态事件以稳定、可序列化的结构传递；不要把敏感配置或密钥发给 WebView。
- 修改 `tauri.conf.json`、窗口标签或 capability 时，确认所有目标窗口仍有权限。

## 6. 验证与提交

提交前至少完成与改动相关的验证：

- 前端：`npm run check`、`npm run build`；
- Rust：`cargo build` 或 `npm run tauri -- build --debug --no-bundle`；
- sidecar：`npm run sidecar`，启动应用后检查 `/health`；
- Python：138 项测试与 `pip check`；
- 涉及窗口/托盘/sidecar 生命周期时，手动检查 `pgrep -fl ai_service` 无残留。

提交与推送规则：

- 只有用户明确要求时才提交或推送；
- 提交信息使用 `feat:`、`fix:`、`chore:`、`docs:` 等前缀；
- 不把无关改动混入同一提交；
- 不提交密钥、`.env`、`dev-settings.conf`、个人路径或下载物。

## 7. 当前阶段

- Phase 0 已完成跨平台打包入口、sidecar 进程组托管、有限次数自动重启和应用单实例。验收范围与命令见 `tauri/README.md`。
- Windows 生命周期回归使用 PowerShell 7，在 `tauri/` 完成调试无打包构建后运行 `.\scripts\test-lifecycle.ps1`。覆盖正常关窗、启动中关窗、重复启动、服务异常恢复与上限、退避中关窗和主进程崩溃。
- 下一步开发桌宠交互。当前窗口播放默认 idle 动画，拖拽、点击穿透和动作切换需要在当前分支实现并验证。

## 8. Claude Code 调用授权

用户已于 2026-11-28 明确授权：在本项目执行任务时，可以在沙箱外调用环境中的 Claude Code，并将任务提示词及完成任务所需的项目文档、代码等上下文发送至其配置的模型服务。授权时的服务为 DeepSeek（`api.deepseek.com`）。

- 此授权持续适用于本项目后续任务，无需为相同调用和必要上下文传输重复征求确认；平台审批规则仍须遵守。
- 仅传输完成当前任务所需的内容，不主动读取或发送无关文件、密钥、凭据或个人数据。
- 不因该授权擅自修改 Claude Code 的模型服务或代理配置。
- Claude Code 的修改应限制在当前任务范围内，主代理负责检查产物及必要验证；提交、推送等操作按用户任务授权执行。

## 9. 文档索引

| 文档 | 用途 |
| --- | --- |
| `docs/communication-protocol.md` | WebSocket 协议 v0.1 |
| `docs/session-data-model.md` | 会话与请求数据结构 |
| `docs/AI服务端技术约束.md` | 已确认的服务端技术选型与边界 |
| `docs/python-service-bootstrap.md` | Python 服务实施记录 |
| `tauri/README.md` | Tauri 开发与 sidecar 构建 |
| `../claude_cache/Tauri_plan.md` | Tauri 重写实施计划（仓库外） |
