"""内存会话、完整轮次提交与历史裁剪。"""

from dataclasses import dataclass, field
from datetime import datetime, timedelta, timezone
from typing import Callable, Literal
from uuid import uuid4

# 会话容量与历史裁剪上限，与通信协议 v0.1 一致
MAX_SESSIONS = 100  # 最大并发会话数
SESSION_IDLE_SECONDS = 30 * 60  # 空闲会话过期时长
MAX_HISTORY_TURNS = 50  # 最多保留的对话轮数
MAX_HISTORY_CHARS = 32_768  # 历史文本总字符上限

MessageRole = Literal["user", "assistant"]


class SessionCapacityError(Exception):
    """会话数量达到上限且没有可回收的空闲会话。"""


def _utc_now() -> datetime:
    return datetime.now(timezone.utc)


@dataclass(slots=True)
class Message:
    """一轮已提交的历史消息，user 与 assistant 各占一条。"""

    message_id: str
    request_id: str
    role: MessageRole
    content: str
    created_at: datetime
    emotion: str | None = None


@dataclass(slots=True)
class Session:
    """一个会话的运行时状态与已提交历史。"""

    session_id: str
    persona_id: str
    persona_version: str
    created_at: datetime
    updated_at: datetime
    messages: list[Message] = field(default_factory=list)
    used_request_ids: set[str] = field(default_factory=set)
    active_request_id: str | None = None


class SessionStore:
    """进程内存会话存储；重启后清空（首阶段实现）。"""

    def __init__(
        self,
        *,
        persona_id: str,
        persona_version: str,
        max_sessions: int = MAX_SESSIONS,
        idle_seconds: int = SESSION_IDLE_SECONDS,
        max_history_turns: int = MAX_HISTORY_TURNS,
        max_history_chars: int = MAX_HISTORY_CHARS,
        clock: Callable[[], datetime] = _utc_now,
    ) -> None:
        self._persona_id = persona_id
        self._persona_version = persona_version
        self._max_sessions = max_sessions
        self._idle_seconds = idle_seconds
        self._max_history_turns = max_history_turns
        self._max_history_chars = max_history_chars
        self._clock = clock
        self._sessions: dict[str, Session] = {}

    def __len__(self) -> int:
        return len(self._sessions)

    def get(self, session_id: str) -> Session | None:
        """获取会话，返回前先清理过期会话。"""
        self._prune()
        return self._sessions.get(session_id)

    def create(self, session_id: str) -> Session:
        """创建会话；容量满时驱逐最久未活动的空闲会话。"""
        self._prune()
        if session_id in self._sessions:
            raise ValueError(f"会话已存在：{session_id}")
        if len(self._sessions) >= self._max_sessions:
            idle = [s for s in self._sessions.values() if s.active_request_id is None]
            if not idle:
                raise SessionCapacityError
            # 无空闲会话可驱逐时拒绝；否则淘汰最久未活动的一个
            victim = min(idle, key=lambda session: session.updated_at)
            del self._sessions[victim.session_id]

        now = self._clock()
        session = Session(
            session_id=session_id,
            persona_id=self._persona_id,
            persona_version=self._persona_version,
            created_at=now,
            updated_at=now,
        )
        self._sessions[session_id] = session
        return session

    def accept_request(self, session: Session, request_id: str) -> None:
        """登记一个新请求为该会话的在途请求。"""
        if request_id in session.used_request_ids:
            raise ValueError(f"请求 ID 已使用：{request_id}")
        if session.active_request_id is not None:
            raise ValueError("会话已有在途请求")
        session.used_request_ids.add(request_id)
        session.active_request_id = request_id
        session.updated_at = self._clock()

    def commit_turn(
        self,
        session: Session,
        request_id: str,
        user_text: str,
        assistant_text: str,
        emotion: str,
    ) -> None:
        """成功完成后整轮提交用户与助手消息，并裁剪历史。"""
        if session.active_request_id != request_id:
            raise ValueError("请求不是该会话的在途请求")
        now = self._clock()
        session.messages.append(
            Message(
                message_id=f"msg_{uuid4().hex}",
                request_id=request_id,
                role="user",
                content=user_text,
                created_at=now,
            )
        )
        session.messages.append(
            Message(
                message_id=f"msg_{uuid4().hex}",
                request_id=request_id,
                role="assistant",
                content=assistant_text,
                created_at=now,
                emotion=emotion,
            )
        )
        session.active_request_id = None
        session.updated_at = now
        self._trim(session)

    def clear_active(self, session: Session, request_id: str) -> None:
        """清除在途请求标记（取消/失败时，本轮不进入历史）。"""
        if session.active_request_id == request_id:
            session.active_request_id = None
        session.updated_at = self._clock()

    def set_persona(self, persona_id: str, persona_version: str) -> int:
        """切换后续新会话的人格并清空全部内存会话。

        调用方需确保当前没有在途请求（例如在锁内检查后再调用）。
        返回清空前的会话数。
        """
        cleared = len(self._sessions)
        self._persona_id = persona_id
        self._persona_version = persona_version
        self._sessions.clear()
        return cleared

    def clear(self) -> None:
        """清空全部会话（服务关闭时调用）。"""
        self._sessions.clear()

    def _prune(self) -> None:
        """删除超过空闲时长且无在途请求的会话。"""
        cutoff = self._clock() - timedelta(seconds=self._idle_seconds)
        for session_id, session in list(self._sessions.items()):
            if session.active_request_id is None and session.updated_at < cutoff:
                del self._sessions[session_id]

    def _trim(self, session: Session) -> None:
        """删除最早的完整轮次，直到满足轮数与字符硬上限。"""
        # 历史消息成对存储（user+assistant），一次删除最前面一整轮
        while len(session.messages) > self._max_history_turns * 2:
            del session.messages[:2]
        while session.messages and self._message_chars(session) > self._max_history_chars:
            del session.messages[:2]

    @staticmethod
    def _message_chars(session: Session) -> int:
        return sum(len(message.content) for message in session.messages)
