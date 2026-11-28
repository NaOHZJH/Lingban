"""开发调试入口：python -m ai_service --port <端口>。"""

import argparse
import sys

import uvicorn

from .app import app

HOST = "127.0.0.1"  # 仅本机回环；正式监听方案仍待确认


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
    args = parser.parse_args(argv)
    uvicorn.run(app, host=HOST, port=args.port, log_level="info")
    return 0


if __name__ == "__main__":
    sys.exit(main())
