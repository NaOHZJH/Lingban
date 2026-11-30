"""协议常量、客户端消息解析与服务端帧构造。"""

import json
import re
from dataclasses import dataclass
from enum import StrEnum
from typing import Any

from .errors import ErrorCode, ProtocolError, is_retryable

# 协议版本与资源上限，与通信协议 v0.1 一致
PROTOCOL_VERSION = "0.1"
MAX_TEXT_CHARS = 8_000  # user_message.text 去首尾空白后的字符上限
MAX_ID_CHARS = 64  # session_id / request_id 长度上限
MAX_WS_FRAME_BYTES = 64 * 1024  # WebSocket 单帧字节上限

_ID_PATTERN = re.compile(rf"^[A-Za-z0-9_-]{{1,{MAX_ID_CHARS}}}$")
_REQUIRED_FIELDS = {"protocol_version", "session_id", "request_id", "type", "payload"}


class Emotion(StrEnum):
    NEUTRAL = "neutral"
    HAPPY = "happy"
    SAD = "sad"
    CURIOUS = "curious"

    @classmethod
    def normalize(cls, value: object) -> "Emotion":
        try:
            return cls(value)
        except (TypeError, ValueError):
            return cls.NEUTRAL


class MessageType(StrEnum):
    USER_MESSAGE = "user_message"
    CANCEL = "cancel"
    TEXT_DELTA = "text_delta"
    EMOTION = "emotion"
    DONE = "done"
    ERROR = "error"


@dataclass(frozen=True, slots=True)
class ClientMessage:
    type: MessageType
    session_id: str
    request_id: str
    text: str | None = None


def _safe_id(value: object) -> str | None:
    return value if isinstance(value, str) and _ID_PATTERN.fullmatch(value) else None


def _invalid(
    *,
    session_id: str | None = None,
    request_id: str | None = None,
    message: str | None = None,
    close_after: bool = False,
    code: ErrorCode = ErrorCode.INVALID_MESSAGE,
) -> ProtocolError:
    return ProtocolError(
        code,
        scope="message",
        session_id=session_id,
        request_id=request_id,
        message=message,
        close_after=close_after,
    )


def parse_client_message(raw: str) -> ClientMessage:
    """解析并校验客户端文本帧；无法解析时抛出 ProtocolError。"""
    try:
        data = json.loads(raw)
    except (json.JSONDecodeError, UnicodeError, RecursionError):
        raise _invalid(message="无法解析 JSON") from None

    if not isinstance(data, dict):
        raise _invalid(message="消息必须是 JSON 对象")

    session_id = _safe_id(data.get("session_id"))
    request_id = _safe_id(data.get("request_id"))

    version = data.get("protocol_version")
    if not isinstance(version, str):
        raise _invalid(session_id=session_id, request_id=request_id, message="缺少协议版本")
    if version != PROTOCOL_VERSION:
        raise _invalid(
            session_id=session_id,
            request_id=request_id,
            message="协议版本不支持",
            close_after=True,
            code=ErrorCode.UNSUPPORTED_VERSION,
        )

    # 顶层字段必须恰好等于公共字段集合，缺失或存在未知字段均拒绝
    if set(data) != _REQUIRED_FIELDS:
        raise _invalid(session_id=session_id, request_id=request_id, message="字段缺失或存在未知字段")

    raw_session_id = data["session_id"]
    raw_request_id = data["request_id"]
    if not isinstance(raw_session_id, str) or not _ID_PATTERN.fullmatch(raw_session_id):
        raise _invalid(session_id=session_id, request_id=request_id, message="session_id 不合法")
    if not isinstance(raw_request_id, str) or not _ID_PATTERN.fullmatch(raw_request_id):
        raise _invalid(session_id=session_id, request_id=request_id, message="request_id 不合法")

    message_type = data["type"]
    if not isinstance(message_type, str):
        raise _invalid(session_id=session_id, request_id=request_id, message="type 必须为字符串")

    payload = data["payload"]
    if not isinstance(payload, dict):
        raise _invalid(session_id=session_id, request_id=request_id, message="payload 必须为对象")

    if message_type == MessageType.USER_MESSAGE.value:
        if set(payload) != {"text"}:
            raise _invalid(session_id=session_id, request_id=request_id, message="payload 字段不合法")
        text = payload["text"]
        if not isinstance(text, str):
            raise _invalid(session_id=session_id, request_id=request_id, message="text 必须为字符串")
        stripped = text.strip()
        if not stripped or len(stripped) > MAX_TEXT_CHARS:
            raise ProtocolError(
                ErrorCode.INVALID_INPUT,
                scope="message",
                session_id=session_id,
                request_id=request_id,
            )
        return ClientMessage(MessageType.USER_MESSAGE, session_id, request_id, stripped)

    if message_type == MessageType.CANCEL.value:
        if payload:
            raise _invalid(session_id=session_id, request_id=request_id, message="cancel payload 必须为空对象")
        return ClientMessage(MessageType.CANCEL, session_id, request_id)

    raise _invalid(session_id=session_id, request_id=request_id, message="未知或不允许的消息类型")


def text_delta_frame(session_id: str, request_id: str, seq: int, text: str) -> dict[str, Any]:
    """构造 text_delta 帧，seq 从 0 连续递增。"""
    return {
        "protocol_version": PROTOCOL_VERSION,
        "session_id": session_id,
        "request_id": request_id,
        "type": MessageType.TEXT_DELTA.value,
        "payload": {"seq": seq, "text": text},
    }


def emotion_frame(session_id: str, request_id: str, emotion: str) -> dict[str, Any]:
    """构造 emotion 帧，value 为情绪枚举值。"""
    return {
        "protocol_version": PROTOCOL_VERSION,
        "session_id": session_id,
        "request_id": request_id,
        "type": MessageType.EMOTION.value,
        "payload": {"value": emotion},
    }


def done_frame(session_id: str, request_id: str, status: str) -> dict[str, Any]:
    """构造 done 帧，status 为 completed 或 cancelled。"""
    return {
        "protocol_version": PROTOCOL_VERSION,
        "session_id": session_id,
        "request_id": request_id,
        "type": MessageType.DONE.value,
        "payload": {"status": status},
    }


def error_frame(error: ProtocolError) -> dict[str, Any]:
    """构造 error 帧；不可得的 ID 为 null，retryable/scope 由错误码决定。"""
    return {
        "protocol_version": PROTOCOL_VERSION,
        "session_id": error.session_id,
        "request_id": error.request_id,
        "type": MessageType.ERROR.value,
        "payload": {
            "code": error.code.value,
            "message": error.message,
            "retryable": is_retryable(error.code),
            "scope": error.scope,
        },
    }
