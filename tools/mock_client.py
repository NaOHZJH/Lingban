"""开发用 WebSocket 模拟客户端。仅用于本地调试，不进入正式交付产物。"""

import argparse
import asyncio
import json
import sys
import uuid
from typing import Any

import websockets


def build_user_message(session_id: str, request_id: str, text: str) -> dict[str, Any]:
    """构造 user_message 帧。"""
    return {
        "protocol_version": "0.1",
        "session_id": session_id,
        "request_id": request_id,
        "type": "user_message",
        "payload": {"text": text},
    }


def build_cancel(session_id: str, request_id: str) -> dict[str, Any]:
    """构造 cancel 帧。"""
    return {
        "protocol_version": "0.1",
        "session_id": session_id,
        "request_id": request_id,
        "type": "cancel",
        "payload": {},
    }


def print_frame(data: dict[str, Any]) -> None:
    """按帧类型打印可读输出：文本增量原样追加，其余带标记换行。"""
    message_type = data.get("type")
    payload = data.get("payload", {})
    if message_type == "text_delta":
        print(payload.get("text", ""), end="", flush=True)
    elif message_type == "emotion":
        print(f"\n[emotion] {payload.get('value')}")
    elif message_type == "done":
        print(f"\n[done] {payload.get('status')}")
    elif message_type == "error":
        print(
            f"\n[error] {payload.get('code')}: {payload.get('message')} "
            f"(scope={payload.get('scope')}, retryable={payload.get('retryable')})"
        )
    else:
        print(f"\n[frame] {data}")


async def cancel_later(websocket: Any, session_id: str, request_id: str, delay: float) -> None:
    """延迟指定秒数后发送取消帧，用于验证打断。"""
    await asyncio.sleep(delay)
    print(f"\n-- 发送取消 session_id={session_id} request_id={request_id} --")
    await websocket.send(json.dumps(build_cancel(session_id, request_id)))


async def run(args: argparse.Namespace) -> int:
    """建立连接、发送 user_message，持续读取直到 done/error。"""
    text = args.text if args.text is not None else input("> ")
    session_id = args.session_id
    request_id = args.request_id or f"req_{uuid.uuid4().hex[:12]}"

    async with websockets.connect(args.url) as websocket:
        print(f"connected: {args.url}")
        await websocket.send(json.dumps(build_user_message(session_id, request_id, text)))
        cancel_task: asyncio.Task[None] | None = None
        if args.cancel_after is not None:
            cancel_task = asyncio.create_task(cancel_later(websocket, session_id, request_id, args.cancel_after))
        try:
            async for raw in websocket:
                try:
                    data = json.loads(raw)
                except json.JSONDecodeError:
                    print(f"\n[invalid frame] {raw!r}")
                    continue
                print_frame(data)
                if data.get("type") in {"done", "error"}:
                    break
        finally:
            if cancel_task is not None:
                cancel_task.cancel()
                await asyncio.gather(cancel_task, return_exceptions=True)
    return 0


def main(argv: list[str] | None = None) -> int:
    """解析参数并运行模拟客户端；连接失败或中断返回非零。"""
    parser = argparse.ArgumentParser(description="开发用 WebSocket 模拟客户端")
    parser.add_argument("--url", default="ws://127.0.0.1:8000/ws", help="WebSocket 地址")
    parser.add_argument("--text", help="发送的文本；省略时从标准输入读取")
    parser.add_argument("--session-id", default="sess_demo", help="会话 ID")
    parser.add_argument("--request-id", help="请求 ID；省略时自动生成")
    parser.add_argument("--cancel-after", type=float, help="发送后等待多少秒自动取消")
    args = parser.parse_args(argv)
    try:
        return asyncio.run(run(args))
    except KeyboardInterrupt:
        return 130
    except OSError as error:
        print(f"连接失败：{error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
