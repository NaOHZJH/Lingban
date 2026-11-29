"""内存会话、完整轮次提交与历史裁剪。"""

from dataclasses import dataclass, field
from datetime import datetime, timedelta, timezone
from typing import Callable, Literal
from uuid import uuid4

MAX_SESSIONS = 100
SESSION_IDLE_SECONDS = 30 * 60
MAX_HISTORY_TURNS = 50
MAX_HISTORY_CHARS = 32_768

MessageRole = Literal["user", "assistant"]


class SessionCapacityError(Exception):
    """会话数量达到上限且没有可回收的空闲会话。"""


def _utc_now() -> datetime:
    return datetime.now(timezone.utc)


@dataclass(slots=True)
class Message:
    message_id: str
    request_id: str
    role: MessageRole
    content: str
    created_at: datetime
    emotion: str | None = None


@dataclass(slots=True)
class Session:
    session_id: str
    persona_id: str
    persona_version: str
    created_at: datetime
    updated_at: datetime
    messages: list[Message] = field(default_factory=list)
    used_request_ids: set[str] = field(default_factory=set)
    active_request_id: str | None = None


class SessionStore:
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
        self._prune()
        return self._sessions.get(session_id)

    def create(self, session_id: str) -> Session:
        self._prune()
        if session_id in self._sessions:
            raise ValueError(f"会话已存在：{session_id}")
        if len(self._sessions) >= self._max_sessions:
            idle = [s for s in self._sessions.values() if s.active_request_id is None]
            if not idle:
                raise SessionCapacityError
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
        if session.active_request_id == request_id:
            session.active_request_id = None
        session.updated_at = self._clock()

    def clear(self) -> None:
        self._sessions.clear()

    def _prune(self) -> None:
        cutoff = self._clock() - timedelta(seconds=self._idle_seconds)
        for session_id, session in list(self._sessions.items()):
            if session.active_request_id is None and session.updated_at < cutoff:
                del self._sessions[session_id]

    def _trim(self, session: Session) -> None:
        while len(session.messages) > self._max_history_turns * 2:
            del session.messages[:2]
        while self._message_chars(session) > self._max_history_chars and len(session.messages) > 2:
            del session.messages[:2]

    @staticmethod
    def _message_chars(session: Session) -> int:
        return sum(len(message.content) for message in session.messages)
