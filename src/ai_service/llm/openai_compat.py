"""OpenAI 兼容接口的异步流式模型接入。

通过 openai 的 AsyncOpenAI 客户端请求任意 OpenAI 兼容端点，严格异步，
支持流式读取、超时与取消。错误统一映射为协议错误码，不向客户端暴露
上游敏感信息。
"""

from collections.abc import AsyncIterator

from openai import APIConnectionError, APITimeoutError, APIStatusError, AsyncOpenAI

from ..config import ServiceConfig
from ..protocol.errors import ErrorCode
from .base import AsyncLLM, ChatMessage, LLMChunk, LLMError


def map_status(status: int) -> ErrorCode:
    """把上游 HTTP 状态码映射为协议错误码。"""
    if status == 429:
        return ErrorCode.RATE_LIMITED
    if status in (401, 403, 404):
        return ErrorCode.MODEL_UNAVAILABLE
    if status >= 500:
        return ErrorCode.MODEL_UNAVAILABLE
    return ErrorCode.INTERNAL_ERROR


def _token_usage(usage: object) -> dict[str, int]:
    """只保留稳定的 token 计数，丢弃 *_details 等可空字段。"""
    result: dict[str, int] = {}
    for key in ("prompt_tokens", "completion_tokens", "total_tokens"):
        value = getattr(usage, key, None)
        if value is not None:
            result[key] = value
    return result


class OpenAICompatibleLLM:
    """基于 OpenAI 兼容接口的真实模型，实现 AsyncLLM 协议。"""

    def __init__(self, config: ServiceConfig, *, client: AsyncOpenAI | None = None) -> None:
        self._model = config.model
        self._owns_client = client is None
        self._client = client or AsyncOpenAI(
            base_url=config.base_url,
            api_key=config.api_key,
            timeout=config.timeout_seconds,
            max_retries=0,
        )

    async def aclose(self) -> None:
        """关闭自身创建的客户端；注入的客户端由调用方负责关闭。"""
        if self._owns_client:
            await self._client.close()

    async def stream(self, messages: list[ChatMessage]) -> AsyncIterator[LLMChunk]:
        payload = [{"role": message.role, "content": message.content} for message in messages]
        try:
            response = await self._client.chat.completions.create(
                model=self._model,
                messages=payload,
                stream=True,
                stream_options={"include_usage": True},
            )
            try:
                async for chunk in response:
                    usage = getattr(chunk, "usage", None)
                    if usage:
                        yield LLMChunk(usage=_token_usage(usage))
                    if not chunk.choices:
                        continue
                    delta = chunk.choices[0].delta
                    text = getattr(delta, "content", None)
                    if text:
                        yield LLMChunk(text=text)
            finally:
                await response.close()
        except APITimeoutError as exc:
            raise LLMError("模型请求超时", code=ErrorCode.MODEL_TIMEOUT) from exc
        except APIConnectionError as exc:
            raise LLMError("无法连接模型服务", code=ErrorCode.MODEL_UNAVAILABLE) from exc
        except APIStatusError as exc:
            raise LLMError("模型服务返回错误", code=map_status(exc.status_code)) from exc
        except LLMError:
            raise
        except Exception as exc:
            raise LLMError("模型调用失败", code=ErrorCode.MODEL_UNAVAILABLE) from exc
