# 客户端调试工具

本目录用于存放仅供开发联调的客户端调试程序，不进入正式安装包。CMake 不为此目标添加 `install()` 规则。

## desktop_pet_ws_cli

`ws_cli.cpp` 使用与正式客户端相同的通信库，连接开发用 Python 后端，发送一条 `user_message`，打印 `text_delta`、`emotion`、`done`、`error` 与断线事件。

```text
desktop_pet_ws_cli --port <port> --text <text>
                   [--host <host>] [--session <id>]
                   [--cancel-after-ms <ms>] [--timeout-ms <ms>]
```

- `--host` 默认 `127.0.0.1`；`--port`、`--text` 必填。
- `--cancel-after-ms` 在发送成功后延迟取消，用于验证点击取消与终态竞态。
- `--timeout-ms` 限制整体等待时间，默认 15000。
- 输出保留错误作用域（`scope`）与 `retryable`，便于区分输入被拒绝和生成请求失败。
- 退出码：`0` 收到 `done`；`2` 参数错误；`3` 超时；`4` 错误终态/本地校验失败；`5` 断线。
- 不读取或打印模型密钥，不承担后端启动和进程管理。

Windows 下使用宽字符入口并将参数转换为 UTF-8，控制台输出切换为 UTF-8 代码页，便于直接联调中文文本。

自动联调脚本见 `../tests/run_integration.py`，使用仓库 mock 后端和临时占位配置。
