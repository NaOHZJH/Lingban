# 灵伴（Lingban）项目执行约定

本文件是仓库内的执行约定，适用于所有在本仓库工作的代理与开发者。开始任务前先阅读本文件；涉及 Tauri 重写时，同时阅读仓库外的 `../claude_cache/Tauri_plan.md`。

## Windows Codex 接手入口（2026-12-16）

**仍在 Phase 0。下一项优先在 `perf/live2d-idle` 验证 WebView2 的混合绘制、重载和五档缩放。** 详细操作见 [Windows 验收清单](docs/live2d-windows-check.md)。仓库外规划不随 Git 同步，Windows 缺少该文件时可先按仓库内记录复测已有功能，涉及架构决策再核对原计划。

1. 在根目录执行 `git status -sb`、`git fetch origin`、`git branch -vv`。保留本机未提交内容。用 `git branch -a --contains 8302961` 核对性能分支，用 `git branch -a --contains 4bb3d9b` 核对通用开发分支。若找不到提交，先确认 Mac 侧代码是否已推送，避免在旧版本重复实现。
2. 交接时 Mac 本地 `perf/live2d-idle` 为 `8302961`，`dev/tauri2` 为 `4bb3d9b`。通用缩放在性能分支对应独立提交 `74a0f52`。性能专项继续在实验分支开发，通用功能继续在开发分支。不要为同步缩放合并整个实验分支。
3. 先按第 3 节准备环境和素材，再按第 7 节复测。将 Windows 版本、WebView2 版本、显卡、系统 DPI、测试提交号、自动化与人工结果、未测项及阻塞原因记录到 `docs/live2d-windows-check.md`。macOS 数据仅供对照。

## 1. 项目现状与分支模型

灵伴是 Windows/macOS 桌面 AI 桌宠。Tauri 路线另有性能实验分支。

| 分支 | 内容 | 规则 |
| --- | --- | --- |
| `main` | 现有 C++ 客户端（`src/client`、`src/pet`、`src/platform`、CMake、third_party） | 保留为回退与参考实现；不要从 Tauri 分支删除或改写它 |
| `dev/tauri2` | Tauri 2 重写分支；C++ 客户端已移除 | 当前主要开发分支；验收后升为长期 `tauri` 分支 |
| `perf/live2d-idle` | Tauri Live2D 性能实验、专用探针与报告 | Windows 性能复测入口，尚未合入开发分支 |

重要约束：

- Tauri 分支不合并进 `main`；`main` 永久保留 C++ 客户端。
- 需要查阅 C++ 实现时，从 `main` 或历史提交读取，不要把它们重新带回 Tauri 分支。
- 架构调整、协议变更、跨分支合并方式等重大决定，先更新计划或单独确认，不要仅凭推断实施。

## 2. 技术栈与目录

Tauri 客户端：

- Tauri 2 + Rust；
- Svelte 5 + Vite + TypeScript（SPA，不使用 SvelteKit SSR）；
- 透明桌宠窗口，PNG 使用 Canvas 2D，Live2D 使用按需加载的 PixiJS 和 Cubism 4 WebGL 适配器；
- Rust 侧 WebSocket 与 `ai_service` sidecar supervisor。

Python 服务：

- Python 3.13、FastAPI、uvicorn、OpenAI 兼容接口；
- 通信协议 v0.1（`docs/communication-protocol.md`）；
- 作为 Tauri sidecar 运行，源码与测试保持不变。

主要目录：

```text
src/ai_service/          Python AI 服务与测试
assets/default/          默认白龙 PNG 素材
assets/fish/             Phase 0 首次启动选用的鱼角色
tauri/                   Tauri 2 客户端
  src/                   Svelte 前端
  src/lib/renderer/      角色清单、播放器、PNG 和 Live2D 渲染器
  tests/                 角色目录单测与浏览器渲染测试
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

### Windows 起步（PowerShell 7）

安装 VS Build Tools 的 C++ 桌面开发组件、Windows SDK、Rust stable MSVC 工具链、WebView2 Runtime、Node 22.6+ 和 Python 3.13。先退出其他灵伴实例。下列命令从仓库根目录开始，已有可用虚拟环境时跳过创建步骤。

```powershell
py -3.13 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -e ".[packaging]"
.\.venv\Scripts\python.exe -m pip check
Set-Location tauri
npm ci
npm run sidecar
npm run check
npm run test:renderer
npm run build
cargo test --locked --manifest-path src-tauri/Cargo.toml --lib
```

- Windows 需单独准备获授权的 `assets/_runtime/live2dcubismcore.min.js`、`assets/local-live2d/miku.model3.json` 和 `assets/local-live2d/miku_sample_t04.model3.json`。保留纹理、动作、物理等相对目录。以上文件均被 Git 忽略。新增后重启 Vite 或重新构建。缺少素材可先测 PNG、失败回退和服务生命周期，真实 Live2D 标为待测。
- 在 `tauri/` 运行 `npm run dev`，打开 `http://localhost:1420/tests/renderer.html`。核对两套模型名称、各档命中、切回 PNG 和最终 PASS。只有 WebGL 圆形掩码通过时不能判定真实模型加载成功。退出当前 Vite 后再启动其他占用 1420 的测试。
- **WebView2 真实窗口**使用 `cargo build --release --locked --manifest-path src-tauri/Cargo.toml` 配合 `node scripts/perf-server.mjs --transition`。按 [Windows 复测步骤](docs/live2d-windows-check.md) 在第二个终端隔离 LOCALAPPDATA 和 WebView2 数据目录并启动 Release 程序。此路径从 devUrl 加载探针，临时目录缺少 settings.conf 时服务未启动属预期。退出探针后用 `npm run tauri dev` 做实际交互复验。
- **单文件与生命周期**使用 `npm run tauri -- build --debug --no-bundle`，再运行 `.\scripts\test-lifecycle.ps1`。该构建加载内嵌前端，不能用于上述 devUrl 探针。退出后用 `Get-Process lingban,ai_service -ErrorAction SilentlyContinue` 检查本轮残留。仅向隔离 mock 的端口设置 `$env:LINGBAN_MOCK_PORT`，再按第 6 节执行带忽略项的 Rust 测试。

### macOS 常用命令

```bash
# 终端若找不到 cargo
source "$HOME/.cargo/env"

# Node 22
nvm use

# 安装前端依赖
cd tauri
npm ci

# 构建/更新 PyInstaller sidecar（产物在 binaries/，已被忽略）
npm run sidecar

# 开发运行
npm run tauri dev

# 前端检查与构建
npm run check
npm run test:renderer
npm run build

# Rust 构建 / 无打包构建
cargo test --locked --manifest-path src-tauri/Cargo.toml --lib
cargo build --manifest-path src-tauri/Cargo.toml
npm run tauri -- build --debug --no-bundle
```

开发时，Rust 在 `tauri dev` 调试模式下优先从项目 `.venv` 启动本地源码，缺少解释器或服务入口时回退至单文件。设置 `LINGBAN_DEV_SIDECAR=packaged` 可在开发时验证单文件。`tauri build`（含 `--debug --no-bundle`）在两个平台均使用 PyInstaller 单文件。首次构建仍需生成 externalBin。修改 Python 后验证打包路径前重跑 `npm run sidecar`。

Python 基线（仓库根目录）：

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
  - `assets/_runtime/` 中的本地 Cubism Core 和 `assets/local-live2d/` 中的测试模型；
  - `dev-settings.conf`、API Key、日志与用户数据。
- sidecar 二进制通过脚本生成，不纳入版本控制；缺少时提示运行 `npm run sidecar`。
- 前端事件/命令类型优先写在 `tauri/src/lib/` 下；避免在多个组件中重复拼装协议字段。
- Rust 与前端之间的状态事件以稳定、可序列化的结构传递；不要把敏感配置或密钥发给 WebView。
- 修改 `tauri.conf.json`、窗口标签或 capability 时，确认所有目标窗口仍有权限。

### 双渲染器（WP0.9）

- Vite 启动和构建时扫描 `assets/<角色>/` 下的 `frames.json` 和 `*.model3.json`，同目录两种格式可并存。增删入口后重启 Vite 或重新构建。角色设置切换外观与桌宠大小，分别使用 WebView localStorage 的 `lingban.character` 和 `lingban.pet.scale` 保存。
- 窗口交互共用 `PetRenderer` 接口。每次切换使用独立画布，首帧成功后再替换和释放旧播放器。保留 PNG 路径的独立运行能力及加载失败回退。透明穿透使用 PNG 像素或 WebGL 缩小掩码，Live2D HitArea 用于动作交互。
- Live2D 只从 `assets/_runtime/live2dcubismcore.min.js` 加载可信 Core。模型资源使用角色目录内的相对路径。Vite 会复制 Git 忽略的本地素材到 dist，分发前检查授权并移除仅供测试的资源。
- Rust 将协议 v0.1 的情绪值通过 `pet-emotion` 转发给桌宠，未知情绪回退为 `neutral`。渲染器无需读取对话内容或模型配置密钥。

## 6. 验证与提交

提交前至少完成与改动相关的验证：

- 前端：`npm run check`、`npm run build`。改动渲染器时加跑 `npm run test:renderer`（Node 22.6+），在 `npm run dev` 下打开 `/tests/renderer.html`。核对输出中是否有真实模型名，单独记录 WebGL 掩码测试和真实 Live2D 验收；
- Rust 对话联调使用隔离 mock 服务的端口作为 `LINGBAN_MOCK_PORT`，在 tauri 目录运行 `cargo test --locked --manifest-path src-tauri/Cargo.toml --lib -- --include-ignored`；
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
- macOS 已验证透明穿透、拖动、单击动作、双击对话、右键菜单、中文输入、Rust WebSocket 流式回复与取消、断线和服务退出清理。当前关闭桌宠退出应用，辅助窗口关闭时隐藏，托盘行为留待后续实现。
- WP0.9 已在 macOS 验证鱼与白龙切换、重启恢复、缺失 Core 回退和 WebGL 图形透明掩码。本地 Miku Free 和 Pro 已通过 macOS 真实模型加载、透明掩码和切回 PNG 验证，独立表情与局部 HitArea 仍待其他模型验证。Windows 需同步验证交互、对话和两种渲染器。
- 保持 Phase 0。macOS 已完成阶段性复测，空闲资源与单文件启动仍有差距。开发环境源码启动的计时不能替代单文件验收。

### WP0.10 实现边界与 Windows 验收顺序

1. **混合绘制**。窗口内、点击、非待机动作和情绪唤醒保持 20 FPS。指针离开且无交互 10 秒后降至 15 FPS，60 秒后降至 10 FPS。待机时只合并同状态、连续、无裁剪的网格，保留物理模拟，暂停该画布的 Pixi 交互调度。保留 Rust 全局坐标检测。窗口外合批帧有细微像素差异，不能直接用于透明命中。
2. **首帧与交互**。进入窗口先用原绘制路径补绘并刷新掩码。两套模型的 `--transition` 输出应有 `idle < first`、`refresh=1`、`pixels=0`、`hits=0`、`ticker=[false,true]` 和最终 `done`。再分别离开 12 秒、65 秒，检查快速移入首次单击、拖动、透明穿透、右键、双击对话、中文选词和 Esc。macOS 的 acceptFirstMouse 不能替代 Windows 焦点测试。
3. **角色重载**。Pixi 对同 URL 的纹理有共享缓存，最后一个使用者退出再释放。连续选择同一模型、Free 和 Pro 互换、切回鱼，检查空帧、上下文丢失、活动画布及缓存。两套模型缺少独立表情和局部 HitArea，这两项需另备素材。
4. **资源与启动**。记录窗口可见性和指针位置。合计本次客户端及所属 WebView2 进程，注明 CPU 是否按单核 100% 归一化、内存指标和采样时长，单列 Python。分别测桌宠可交互与单文件服务首次 /health 成功。实验分支的 `perf-macos.py` 和 `measure-sidecar-macos.py` 依赖 macOS，Windows 需另行采集进程指标。
5. **最后复核缩放**。两分支已支持 50%、75%、100%、125%、150%，默认 100%。窗口和 Live2D 画布为 160～480，交互基准为 320×320。检查系统 DPI 与应用缩放叠加、跨显示器移动、屏幕边缘、PNG 与 Live2D 命中、对话跟随和重启恢复。选择 75% 后应恢复为 240×240 逻辑窗口。`--sizes` 的 20 FPS 与 10 FPS 为强制对照档，不能替代自然待机切换测试。

### macOS 对照数据（2026-12-16）

- 两套真实模型的首次补绘恢复后与同姿态原绘制一致，人工复核首次点击、穿透和缩放通过。五档尺寸共 20 组有效样本，10 FPS 合批 CPU 为 6.36%～7.36%，仍超过空闲 CPU < 2% 的建议目标。动态降帧不能计作持续 20 FPS 达标。
- 738 秒长测共 54 次选择，活动上下文丢失 0 次，每次切回 PNG 纹理缓存归零。客户端物理占用采样峰值约 249 MiB，最终约 168 MiB，RSS 仍偏高。约 210 MB 是空闲参考线，仍需长测和统一内存口径。
- 新构建单文件从客户端启动到 /health 成功为 20.08、15.10、16.49 秒，三次均正常退出。服务仍超出 5～8 秒预算。桌宠启动到可交互 ≤ 2 秒需单独测量。保持双平台单文件方案，不擅自更改打包布局或超时。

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
| `docs/phase0-macos.md` | macOS 验收证据、性能和开发启动复测 |
| `docs/dual-renderer.md` | WP0.9 双渲染器接入、角色目录与验收 |
| `docs/live2d-windows-check.md` | Windows WebView2 探针和人工验收（实验分支） |
| `docs/live2d-performance.md` | 动态调度、常驻开销、长测与尺寸采样（实验分支） |
| `docs/live2d-pipeline.md` | 合批、首帧和纹理重载验证（实验分支） |
| `docs/phase0-performance-macos.md` | 优化前的性能基线和采样口径（实验分支） |
| `tauri/README.md` | Tauri 开发与 sidecar 构建 |
| `../claude_cache/Tauri_plan.md` | Tauri 重写实施计划（仓库外） |
