"""连接、在途请求注册与取消。"""

import asyncio
from dataclasses import dataclass, field
from datetime import datetime, timezone
from typing import Any
from uuid import uuid4

from starlette.websockets import WebSocket, WebSocketDisconnect

from .sessions import Session

TERMINAL_STATUSES = frozenset({"completed", "cancelled", "failed"})


class ConnectionClosed(Exception):
    """向客户端发送失败或连接已关闭。"""


@dataclass(slots=True)
class Connection:
    """一条 WebSocket 连接及其归属的请求，负责串行安全地发送帧。"""

    websocket: WebSocket
    connection_id: str = field(default_factory=lambda: f"conn_{uuid4().hex}")
    closed: bool = False
    send_lock: asyncio.Lock = field(default_factory=asyncio.Lock)
    owned_requests: set[tuple[str, str]] = field(default_factory=set)

    async def send(self, frame: dict[str, Any]) -> bool:
        if self.closed:
            return False
        async with self.send_lock:
            if self.closed:
                return False
            try:
                await self.websocket.send_json(frame)
                return True
            except (WebSocketDisconnect, RuntimeError, OSError):
                self.closed = True
                return False


@dataclass(slots=True)
class RequestState:
    """一个生成请求的运行状态，仅服务端内部使用。"""

    session_id: str
    request_id: str
    user_text: str
    status: str = "running"
    assistant_buffer: str = ""
    next_seq: int = 0
    emotion: str | None = None
    started_at: datetime = field(default_factory=lambda: datetime.now(timezone.utc))
    finished_at: datetime | None = None
    error_code: str | None = None


@dataclass(slots=True)
class RequestHandle:
    """请求句柄：关联状态、归属连接与异步任务，驱动取消。"""

    session: Session
    state: RequestState
    connection_id: str
    task: asyncio.Task[None] | None = None
    status: str = "running"
    cancel_requested: bool = False

    @property
    def request_id(self) -> str:
        return self.state.request_id

    @property
    def key(self) -> tuple[str, str]:
        return self.state.session_id, self.state.request_id

    def mark_terminal(self, status: str, *, error_code: str | None = None) -> None:
        self.status = status
        self.state.status = status
        self.state.error_code = error_code
        self.state.finished_at = datetime.now(timezone.utc)


class RequestRegistry:
    """在途请求注册表，支持按请求或按连接取消。"""

    def __init__(self) -> None:
        self._handles: dict[tuple[str, str], RequestHandle] = {}

    def __len__(self) -> int:
        return len(self._handles)

    def register(self, handle: RequestHandle) -> None:
        self._handles[handle.key] = handle

    def get(self, session_id: str, request_id: str) -> RequestHandle | None:
        return self._handles.get((session_id, request_id))

    def remove(self, handle: RequestHandle) -> None:
        self._handles.pop(handle.key, None)

    def request_cancel(self, handle: RequestHandle) -> bool:
        if handle.status in TERMINAL_STATUSES or handle.status == "cancelling":
            return False
        handle.status = "cancelling"
        handle.state.status = "cancelling"
        handle.cancel_requested = True
        if handle.task is not None and not handle.task.done():
            handle.task.cancel()
        return True

    def cancel_connection(self, connection_id: str) -> list[asyncio.Task[None]]:
        """断线清理：取消归属该连接的请求，不发送终止帧。"""
        tasks: list[asyncio.Task[None]] = []
        for handle in list(self._handles.values()):
            if handle.connection_id != connection_id:
                continue
            if handle.status in TERMINAL_STATUSES:
                self.remove(handle)
                continue
            handle.status = "cancelling"
            handle.state.status = "cancelling"
            if handle.session.active_request_id == handle.request_id:
                handle.session.active_request_id = None
            self.remove(handle)
            if handle.task is not None and not handle.task.done():
                handle.task.cancel()
                tasks.append(handle.task)
        return tasks

    def cancel_all(self) -> list[asyncio.Task[None]]:
        """服务关闭清理：取消全部请求，不发送终止帧。"""
        tasks: list[asyncio.Task[None]] = []
        for handle in list(self._handles.values()):
            if handle.status in TERMINAL_STATUSES:
                self.remove(handle)
                continue
            handle.status = "cancelling"
            handle.state.status = "cancelling"
            if handle.session.active_request_id == handle.request_id:
                handle.session.active_request_id = None
            self.remove(handle)
            if handle.task is not None and not handle.task.done():
                handle.task.cancel()
                tasks.append(handle.task)
        return tasks
