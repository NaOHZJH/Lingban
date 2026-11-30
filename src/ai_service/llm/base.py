"""异步 LLM 接口。"""

from collections.abc import AsyncIterator
from dataclasses import dataclass
from typing import Protocol

from ..protocol.errors import ErrorCode
from ..protocol.models import Emotion


@dataclass(frozen=True, slots=True)
class ChatMessage:
    role: str
    content: str


@dataclass(frozen=True, slots=True)
class LLMChunk:
    text: str | None = None
    emotion: Emotion | None = None
    usage: dict[str, int] | None = None


class LLMError(Exception):
    def __init__(self, message: str, *, code: ErrorCode = ErrorCode.MODEL_UNAVAILABLE) -> None:
        self.code = code
        super().__init__(message)


class AsyncLLM(Protocol):
    def stream(self, messages: list[ChatMessage]) -> AsyncIterator[LLMChunk]:
        """异步流式产出一轮回复；调用方可随时取消。"""
        ...
