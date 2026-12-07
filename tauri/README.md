# Lingban Tauri 客户端

灵伴的 Tauri 2 客户端脚手架：Rust 核心 + Svelte 5 + TypeScript + Vite。

## 开发

首次运行或 sidecar 变更后，先构建 PyInstaller 服务：

```bash
npm run sidecar
```

然后启动：

```bash
npm run tauri dev
```

应用启动时会自动拉起 `ai_service` sidecar，退出时通过 `/shutdown` 关闭。
调试构建在缺少 `settings.conf` 时会使用数据目录下的 `dev-settings.conf` 与 `--mock`。

## 构建前端

```bash
npm run build
```

## 检查

```bash
npm run check
```

## 相关文档

- 通信协议：`../docs/communication-protocol.md`
- 仓库说明：`../README.md`
