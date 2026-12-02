"""开发用异步模拟模型。"""

import asyncio
from collections.abc import AsyncIterator

from .base import ChatMessage, LLMChunk
from .emotion import classify_emotion


class MockLLM:
    def __init__(self, *, delay: float = 0.02, chunk_size: int = 4) -> None:
        self._delay = delay
        self._chunk_size = chunk_size

    async def stream(self, messages: list[ChatMessage]) -> AsyncIterator[LLMChunk]:
        text = messages[-1].content if messages else ""
        reply = self._reply(text)
        for index in range(0, len(reply), self._chunk_size):
            await asyncio.sleep(self._delay)
            yield LLMChunk(text=reply[index : index + self._chunk_size])
        await asyncio.sleep(self._delay)
        yield LLMChunk(emotion=classify_emotion(text))

    @staticmethod
    def _reply(text: str) -> str:
        return f"我听到了：{text[:120]}。我会在这里陪着你。"
