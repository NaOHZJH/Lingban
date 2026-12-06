"""开发调试入口：python -m ai_service --port <端口>。"""

import argparse
import sys
from pathlib import Path

import uvicorn

from .app import create_app
from .llm.mock import MockLLM
from .paths import resolve_paths
from .protocol.models import MAX_WS_FRAME_BYTES

HOST = "127.0.0.1"  # 仅本机回环；正式监听方案仍待确认


def _absolute_path(value: str) -> Path:
    path = Path(value)
    if not path.is_absolute():
        raise argparse.ArgumentTypeError(f"必须为绝对路径：{value!r}")
    return path


def _port(value: str) -> int:
    try:
        port = int(value)
    except ValueError:
        raise argparse.ArgumentTypeError(f"端口必须是整数：{value!r}") from None
    if not 1 <= port <= 65535:
        raise argparse.ArgumentTypeError(f"端口超出范围 1-65535：{port}")
    return port


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="python -m ai_service",
        description="启动 AI 桌宠后端服务（开发调试用）",
    )
    parser.add_argument("--port", type=_port, required=True, help="监听端口，必须显式指定")
    parser.add_argument("--config", type=Path, help="配置文件绝对路径")
    parser.add_argument(
        "--character-card",
        type=_absolute_path,
        help="角色卡 JSON 绝对路径，优先于 config.toml 的 [character].card",
    )
    parser.add_argument("--data-dir", type=Path, help="用户数据根目录绝对路径")
    parser.add_argument("--mock", action="store_true", help="使用内置模拟模型，不访问真实模型")
    args = parser.parse_args(argv)
    try:
        paths = resolve_paths(args.config, args.data_dir)
    except ValueError as exc:
        parser.error(str(exc))
    llm = MockLLM() if args.mock else None
    app = create_app(paths, llm=llm, character_card=args.character_card)
    # 显式持有 Server，供 /shutdown 端点置位 should_exit 触发优雅关闭。
    server = uvicorn.Server(
        uvicorn.Config(
            app,
            host=HOST,
            port=args.port,
            log_level="info",
            ws_max_size=MAX_WS_FRAME_BYTES,
        )
    )
    app.state.request_shutdown = lambda: setattr(server, "should_exit", True)
    server.run()
    return 0


if __name__ == "__main__":
    sys.exit(main())
