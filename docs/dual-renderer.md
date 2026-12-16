# WP0.9 双渲染器实施计划

此文补充 Phase 0 的动画验证。保留现有协议和配置格式，继续使用 Rust 管理窗口、全局光标和服务。两个渲染器共用桌宠交互，均在 WebView 内运行。

1. 将 PNG 播放、32 帧缓存、预取和透明命中从 Svelte 组件分离，保留 fish 默认角色与动作回退。
2. 在构建时发现 assets 下的角色。增加角色选择与独立画布，切换时释放资源，加载失败保留可用角色。
3. 动态加载 Live2D WebGL 渲染器。模型和 Cubism Core 由本地提供。验证动作、表情、视线和透明区域穿透。
4. 接入协议 v0.1 的情绪事件。仅把情绪值发给桌宠。
5. 验证类型、构建、资源选择、缺失依赖和切换。分别记录 macOS 与 Windows 真机验收结果。

## 角色接入

在 tauri 目录执行 `npm ci`，已有可用 sidecar 时执行 `npm run tauri dev`。右键桌宠选择“角色设置（原型）”，点击角色名称。新角色画出首帧后才会替换旧画布。成功选择的入口按 WebView 来源保存在 localStorage，首次启动优先使用 fish。角色选择不会修改 AI 人格和配置文件。

Vite 启动和构建时扫描 assets 下的一级角色目录。每个 frames.json 和每个 *.model3.json 都是独立选项，允许同目录两种格式并存。新增、移除文件后重启 Vite 或重新构建。本阶段不扫描用户数据目录。

```text
assets/
  fish/frames.json
  default/frames.json
  _runtime/live2dcubismcore.min.js
  local-live2d/
    pet.model3.json
    pet.moc3
    textures/texture_00.png
    motions/idle.motion3.json
    expressions/happy.exp3.json
```

上面最后两个目录仅示意，仓库不附带 Cubism Core 或模型。把可信的 [Cubism SDK for Web](https://www.live2d.com/en/sdk/download/web/) 中的 Core 脚本放到指定位置，并使用有权使用的完整模型目录。文件名以模型清单为准，引用使用角色目录内的相对路径。当前支持 Cubism 4 适配器可读取的 model3 格式。先核实模型与 Core 版本兼容性。Core 脚本会在桌宠 WebView 中执行，请勿从模型包中自动安装脚本。

**打包注意**：_runtime 和 local-live2d 已被 Git 忽略，Vite 仍会把它们复制到 dist。分发前核实 Core 和模型的授权范围，并移除仅用于个人测试的资源。

## 代码与行为

| 位置 | 职责 |
| --- | --- |
| tauri/vite.config.ts、catalog.ts | 构建角色清单，编码中文与空格，限制资源引用路径 |
| Pet.svelte、App.svelte | 光标、穿透、拖动、菜单、切换和错误反馈 |
| lib/renderer/player.ts | 首帧成功后替换画布，调度 20 FPS 目标帧率，清理旧播放器 |
| sprite.ts、frames.ts | Canvas 2D、透明度命中、32 帧缓存、预取和过渡 |
| live2d.ts、webgl.ts | 按需加载 PixiJS 和 Cubism 4 适配器，WebGL 绘制，160×160 透明度掩码 |
| src-tauri/src/chat.rs | 仅将协议定义的情绪值转发给桌宠，未知值按 neutral 处理 |

- PNG 待机使用 idle、rest、walk、drag 的首个可用动作。单击依次尝试 click、eat、walk，情绪使用同名动作。
- Live2D 根据模型定义自动播放 Idle 或 Rest，视线随桌宠窗口内的光标移动。点击优先尝试 Tap 加命中区域名称，再尝试 Click、TapBody、Tap，拖动先尝试 Drag，再尝试 Flick。情绪优先用同名表情，其次尝试同名动作，名称匹配忽略大小写。
- 初次加载失败时尝试可用 PNG。切换加载失败保留旧角色并在设置中报告。运行时 Live2D 绘制失败会尝试切回 PNG。PNG 路径无需加载 Cubism Core。

## 验证与待办

在 tauri 目录运行以下命令。目录测试需要支持 TypeScript 类型擦除的 Node 22.6+。

```bash
npm run test:renderer
npm run check
npm run build
cargo test --locked --manifest-path src-tauri/Cargo.toml --lib
npm run tauri -- build --debug --no-bundle
```

另用 `npm run dev` 启动 Vite，访问 `http://localhost:1420/tests/renderer.html`。此测试页面仅用于开发。它会绘制两个 PNG 角色，模拟缺失资源，绘制 WebGL 图形验证透明掩码。若扫描到 Live2D 条目，还会依次尝试加载并调用跟随、点击和表情。页面显示 PASS 时需核对是否包含实际模型名称。

| 项目 | macOS 12.4 arm64 | Windows |
| --- | --- | --- |
| PNG、透明命中、缺失 Core 保留原角色、WebGL 圆形掩码 | WKWebView 自动测试通过 | 待测 |
| 设置页切换、单画布、重启恢复 | Tauri 开发构建自动测试通过 | 待测 |
| 真实模型、纹理、物理文件、Idle、Tap、Flick | Free、Pro 加载通过，详见下文 | 待测 |
| 独立表情、局部 HitArea、缩放、GPU/CPU、长时间切换、丢失上下文恢复 | 待测 | 待测 |

以上结果不能替代真实模型的双平台验收。验收时记录 WebView 版本、Core 版本、模型、首帧时间和空闲资源占用，并对照 Phase 0 性能门槛。

## WP0.9 真实模型验证计划（2026-12-15）

1. 用本地 Free 和 Pro 两套模型核对清单、MOC3、纹理、物理及动作引用，原始压缩包和编辑器工程留在本地 build/live2d 目录中。
2. 在 WebKit 验证两套模型的实际可见像素、透明命中、动作加载和切回 PNG。无 HitArea 时使用透明掩码和 Tap，拖动优先 Drag，缺失时尝试 Flick。
3. 在 Tauri 开发窗口复核切换、穿透与拖动。Windows WebView2 同步复测。独立表情和局部命中需要额外模型验证。

### macOS 本地结果

- 项目内的 build/live2d/miku_ja.zip 与下载原件逐字节一致，编辑器文件保留在压缩包内。仅将两套 runtime 的内容放入 assets/local-live2d/。Core 来自 Live2D 官方托管地址。以上文件仅供本地测试，其他机器需单独准备。
- 两套模型的模型清单、纹理、物理、显示信息和 16 个动作文件引用已核对。Free 使用旧式 PARAM_ANGLE_X 等 ID，按实际参数表兼容视线和呼吸绑定，Pro 保留标准 ID。两套模型都没有独立表情或 HitArea。
- WKWebView 加载构建后的测试页，Free（miku）选中到首帧 229 ms，Pro（miku_sample_t04）201 ms。40×40 采样网格分别命中 447 和 431 个点。两者均请求了 Idle、Tap、Flick 动作，拖动后仍可见，并能切回鱼角色。测试页先执行缺失模型回退，以上时间不包含首次加载 Core 和适配器的成本。
- Tauri 开发窗口实测发现首次单击可能只激活窗口。仅为 pet 开启 acceptFirstMouse。复测日志记录一次 pointerdown 和 pointerup 后即加载 Pro 的 Tap 动作文件。用户确认首次单击播放动作、双击正常打开对话，未更改 280 ms 双击判定。

下一阶段的实验范围见 [WP0.10 Live2D 性能优化](live2d-performance.md)。

## 桌宠缩放计划（2026-12-16）

通用缩放功能在 dev/tauri2 验证并独立提交，随后将这一提交单独应用到 perf/live2d-idle，尺寸性能实验仅保留在实验分支。两条分支都不改动 main。缩放只作用于桌宠，角色设置选择 50%、75%、100%、125%、150%，默认 100%。按 WebView 保存偏好。以 320×320 为逻辑交互坐标系，显示窗口尺寸和 Live2D 绘制分辨率同步变化。窗口尽量保持底部中心不动，必要时限制到当前显示器工作区。验证缩放后指针命中、拖动、气泡位置、切换角色和重新启动。

macOS 验证通过。WKWebView 中两套模型在 160、240、320、400、480 像素下均有有效画面，透明角落未命中，命中范围稳定。Rust 6 项测试（含隔离 mock）和前端 5 项测试通过。用户在 50%、150%、75% 实机检查后确认缩放无裁切、点击穿透和气泡打开正常。保留 75% 退出，重启后读取到桌宠原生窗口为 240×240。跨显示器与 Windows 仍需复验。
