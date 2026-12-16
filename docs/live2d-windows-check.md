# WP0.10 Windows WebView2 复测

当前状态为待执行。macOS 的 WKWebView 数据不覆盖 Windows 的事件时序和资源开销。

## 准备

在 Windows 10 或 11 桌面使用 PowerShell 7。先按 [Tauri README](../tauri/README.md) 安装依赖并准备 externalBin、本地 Core 和两套测试模型。退出灵伴及其他占用 1420 端口的程序。在 tauri 目录执行以下命令。

```powershell
npm run check
npm run test:renderer
npm run build
cargo build --release --locked --manifest-path src-tauri/Cargo.toml
```

这里使用读取 devUrl 的 Cargo Release 客户端。Tauri 打包后的客户端直接加载内嵌资源，不会使用测试服务器。

## 自动验证切换

在第一个终端启动探针，等待 READY。

```powershell
node scripts/perf-server.mjs --transition
```

在第二个独立 PowerShell 终端中切换至 tauri 目录。只为子进程指定隔离数据目录，避免加载个人服务配置。服务提示缺少 settings.conf 属预期行为。

```powershell
$run = Join-Path $env:TEMP ("lingban-webview-" + [guid]::NewGuid().ToString("N"))
$null = New-Item -ItemType Directory -Path $run
$info = [Diagnostics.ProcessStartInfo]::new((Resolve-Path 'src-tauri/target/release/lingban.exe').Path)
$info.UseShellExecute = $false
$info.Environment['LOCALAPPDATA'] = $run
$info.Environment['WEBVIEW2_USER_DATA_FOLDER'] = Join-Path $run 'webview'
$client = [Diagnostics.Process]::Start($info)
```

窗口保持可见。检查第一个终端的 PERF 输出，必须出现两套模型各自的 transition 记录与最终 done。两套均应满足 idle 小于 first，refresh 为 1，pixels 和 hits 均为 0，ticker 为 [false,true]。测试服务器只收集记录，需在第二个终端正常关闭客户端，再在第一个终端按 Ctrl+C。

```powershell
$client.CloseMainWindow()
$client.WaitForExit(10000)
```

## 系统交互验收

用 npm run tauri dev 启动实际应用，分别切换到两套模型。每套执行离开窗口 12 秒和 65 秒两种场景。快速移入身体中心首次单击、双击对话、透明边缘点穿、拖动和切回鱼均需正常。记录 OS、WebView2 版本、显示器缩放、显卡、两套模型结果与异常日志。CPU 和内存单独汇总主进程及属于本实例的 WebView2 进程，记录采样时长和 CPU 核数口径。不要把其他应用的 WebView2 进程计入。
