"""OpenAI 兼容模型接入测试（httpx MockTransport，无网络）。"""

import json
import unittest

import httpx
from openai import APIConnectionError, APITimeoutError, AsyncOpenAI

from ai_service.config import ServiceConfig
from ai_service.llm.base import ChatMessage, LLMError
from ai_service.llm.openai_compat import OpenAICompatibleLLM
from ai_service.protocol.errors import ErrorCode
from ai_service.protocol.models import Emotion

BASE_URL = "https://test.invalid/v1"


def make_config(**overrides) -> ServiceConfig:
    values = dict(base_url=BASE_URL, model="test-model", api_key="secret")
    values.update(overrides)
    return ServiceConfig(**values)


def _delta(i: int, content: str) -> str:
    content_json = json.dumps(content, ensure_ascii=False)
    return (
        f'data: {{"id":"c{i}","object":"chat.completion.chunk","created":0,'
        f'"model":"test-model","choices":[{{"index":0,"delta":{{"content":{content_json}}},'
        f'"finish_reason":null}}]}}\n\n'
    )


def sse(*contents: str) -> bytes:
    body = "".join(_delta(i, text) for i, text in enumerate(contents)) + "data: [DONE]\n\n"
    return body.encode("utf-8")


class _RaisingCompletions:
    def __init__(self, exc: Exception) -> None:
        self._exc = exc

    async def create(self, **kwargs):
        raise self._exc


class _RaisingChat:
    def __init__(self, exc: Exception) -> None:
        self._exc = exc

    @property
    def completions(self):
        return _RaisingCompletions(self._exc)


class _RaisingClient:
    def __init__(self, exc: Exception) -> None:
        self._exc = exc

    @property
    def chat(self):
        return _RaisingChat(self._exc)


class OpenAICompatibleLLMTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self) -> None:
        self._clients: list[AsyncOpenAI] = []

    async def asyncTearDown(self) -> None:
        for client in self._clients:
            await client.close()

    def _client(self, handler) -> AsyncOpenAI:
        transport = httpx.MockTransport(handler)
        http_client = httpx.AsyncClient(transport=transport)
        client = AsyncOpenAI(api_key="secret", base_url=BASE_URL, http_client=http_client)
        self._clients.append(client)
        return client

    async def test_streams_text_deltas_and_forwards_request(self) -> None:
        captured: list[dict] = []

        def handler(request: httpx.Request) -> httpx.Response:
            captured.append(json.loads(request.read()))
            return httpx.Response(
                200,
                content=sse("你", "好", "呀"),
                headers={"content-type": "text/event-stream"},
            )

        llm = OpenAICompatibleLLM(make_config(), client=self._client(handler))
        chunks = [chunk async for chunk in llm.stream([ChatMessage("user", "你好")])]
        texts = [chunk.text for chunk in chunks if chunk.text is not None]
        self.assertEqual(texts, ["你好呀"])
        emotions = [chunk.emotion for chunk in chunks if chunk.emotion is not None]
        self.assertEqual(emotions, [Emotion.NEUTRAL])

        self.assertEqual(len(captured), 1)
        self.assertEqual(captured[0]["model"], "test-model")
        self.assertEqual(captured[0]["messages"], [{"role": "user", "content": "你好"}])
        self.assertTrue(captured[0]["stream"])
        self.assertEqual(captured[0]["max_tokens"], 1024)

    async def test_forwards_custom_max_output_tokens(self) -> None:
        captured: list[dict] = []

        def handler(request: httpx.Request) -> httpx.Response:
            captured.append(json.loads(request.read()))
            return httpx.Response(
                200,
                content=sse("ok"),
                headers={"content-type": "text/event-stream"},
            )

        llm = OpenAICompatibleLLM(make_config(max_output_tokens=321), client=self._client(handler))
        _ = [chunk async for chunk in llm.stream([ChatMessage("user", "hi")])]
        self.assertEqual(captured[0]["max_tokens"], 321)

    async def test_skips_empty_choices_and_empty_delta(self) -> None:
        body = (
            _delta(0, "只有这一段")
            + 'data: {"id":"c1","object":"chat.completion.chunk","created":0,'
            '"model":"test-model","choices":[]}\n\n'
            + 'data: {"id":"c2","object":"chat.completion.chunk","created":0,'
            '"model":"test-model","choices":[{"index":0,"delta":{},"finish_reason":"stop"}]}\n\n'
            + "data: [DONE]\n\n"
        )

        def handler(request: httpx.Request) -> httpx.Response:
            return httpx.Response(
                200,
                content=body.encode("utf-8"),
                headers={"content-type": "text/event-stream"},
            )

        llm = OpenAICompatibleLLM(make_config(), client=self._client(handler))
        chunks = [chunk async for chunk in llm.stream([ChatMessage("user", "x")])]
        texts = [chunk.text for chunk in chunks if chunk.text is not None]
        self.assertEqual(texts, ["只有这一段"])

    async def test_captures_usage_from_final_chunk(self) -> None:
        body = (
            _delta(0, "你好")
            + 'data: {"id":"c1","object":"chat.completion.chunk","created":0,'
            '"model":"test-model","choices":[],'
            '"usage":{"prompt_tokens":11,"completion_tokens":3,"total_tokens":14}}\n\n'
            + "data: [DONE]\n\n"
        )

        def handler(request: httpx.Request) -> httpx.Response:
            return httpx.Response(
                200,
                content=body.encode("utf-8"),
                headers={"content-type": "text/event-stream"},
            )

        llm = OpenAICompatibleLLM(make_config(), client=self._client(handler))
        chunks = [chunk async for chunk in llm.stream([ChatMessage("user", "x")])]
        self.assertEqual([chunk.text for chunk in chunks if chunk.text is not None], ["你好"])
        usages = [chunk.usage for chunk in chunks if chunk.usage is not None]
        self.assertEqual(usages, [{"prompt_tokens": 11, "completion_tokens": 3, "total_tokens": 14}])

    async def test_strips_trailing_emotion_marker(self) -> None:
        def handler(request: httpx.Request) -> httpx.Response:
            return httpx.Response(
                200,
                content=sse("今天好", "开心", "\n[emotion:", "happy]"),
                headers={"content-type": "text/event-stream"},
            )

        llm = OpenAICompatibleLLM(make_config(), client=self._client(handler))
        chunks = [chunk async for chunk in llm.stream([ChatMessage("user", "今天好开心")])]
        texts = "".join(chunk.text for chunk in chunks if chunk.text is not None)
        emotions = [chunk.emotion for chunk in chunks if chunk.emotion is not None]
        self.assertEqual(texts, "今天好开心")
        self.assertEqual(emotions, [Emotion.HAPPY])

    async def test_no_marker_uses_rule_fallback(self) -> None:
        def handler(request: httpx.Request) -> httpx.Response:
            return httpx.Response(
                200,
                content=sse("好呀", "没问题"),
                headers={"content-type": "text/event-stream"},
            )

        llm = OpenAICompatibleLLM(make_config(), client=self._client(handler))
        chunks = [chunk async for chunk in llm.stream([ChatMessage("user", "我很难过")])]
        texts = "".join(chunk.text for chunk in chunks if chunk.text is not None)
        emotions = [chunk.emotion for chunk in chunks if chunk.emotion is not None]
        self.assertEqual(texts, "好呀没问题")
        self.assertEqual(emotions, [Emotion.SAD])

    async def test_invalid_marker_kept_as_text(self) -> None:
        def handler(request: httpx.Request) -> httpx.Response:
            return httpx.Response(
                200,
                content=sse("回复", "[emotion:angry]"),
                headers={"content-type": "text/event-stream"},
            )

        llm = OpenAICompatibleLLM(make_config(), client=self._client(handler))
        chunks = [chunk async for chunk in llm.stream([ChatMessage("user", "你好")])]
        texts = "".join(chunk.text for chunk in chunks if chunk.text is not None)
        emotions = [chunk.emotion for chunk in chunks if chunk.emotion is not None]
        self.assertEqual(texts, "回复[emotion:angry]")
        self.assertEqual(emotions, [Emotion.NEUTRAL])

    async def test_long_reply_strips_marker_across_buffer(self) -> None:
        long_text = "这是一个很长的回复内容用来测试尾缓冲。" * 4

        def handler(request: httpx.Request) -> httpx.Response:
            return httpx.Response(
                200,
                content=sse(long_text, "[emotion:happy]"),
                headers={"content-type": "text/event-stream"},
            )

        llm = OpenAICompatibleLLM(make_config(), client=self._client(handler))
        chunks = [chunk async for chunk in llm.stream([ChatMessage("user", "你好")])]
        texts = "".join(chunk.text for chunk in chunks if chunk.text is not None)
        emotions = [chunk.emotion for chunk in chunks if chunk.emotion is not None]
        self.assertEqual(texts, long_text)
        self.assertEqual(emotions, [Emotion.HAPPY])

    async def test_maps_status_errors(self) -> None:
        cases = {
            400: ErrorCode.INTERNAL_ERROR,
            401: ErrorCode.MODEL_UNAVAILABLE,
            403: ErrorCode.MODEL_UNAVAILABLE,
            404: ErrorCode.MODEL_UNAVAILABLE,
            422: ErrorCode.INTERNAL_ERROR,
            429: ErrorCode.RATE_LIMITED,
            500: ErrorCode.MODEL_UNAVAILABLE,
        }
        for status, expected in cases.items():
            with self.subTest(status=status):
                def handler(request: httpx.Request, status: int = status) -> httpx.Response:
                    return httpx.Response(status, json={"error": {"message": "boom"}})

                llm = OpenAICompatibleLLM(make_config(), client=self._client(handler))
                with self.assertRaises(LLMError) as caught:
                    async for _ in llm.stream([ChatMessage("user", "hi")]):
                        pass
                self.assertEqual(caught.exception.code, expected)

    async def test_maps_timeout_and_connection_errors(self) -> None:
        request = httpx.Request("POST", f"{BASE_URL}/chat/completions")
        cases = [
            (APITimeoutError(request=request), ErrorCode.MODEL_TIMEOUT),
            (APIConnectionError(request=request), ErrorCode.MODEL_UNAVAILABLE),
        ]
        for exc, expected in cases:
            with self.subTest(exc=type(exc).__name__):
                llm = OpenAICompatibleLLM(make_config(), client=_RaisingClient(exc))
                with self.assertRaises(LLMError) as caught:
                    async for _ in llm.stream([ChatMessage("user", "hi")]):
                        pass
                self.assertEqual(caught.exception.code, expected)


if __name__ == "__main__":
    unittest.main()
