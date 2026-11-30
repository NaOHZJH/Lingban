"""协议错误码、提示文案与错误对象。"""

from enum import StrEnum
from typing import Literal

ErrorScope = Literal["request", "message"]


class ErrorCode(StrEnum):
    INVALID_MESSAGE = "INVALID_MESSAGE"
    UNSUPPORTED_VERSION = "UNSUPPORTED_VERSION"
    INVALID_INPUT = "INVALID_INPUT"
    SESSION_BUSY = "SESSION_BUSY"
    DUPLICATE_REQUEST = "DUPLICATE_REQUEST"
    REQUEST_NOT_FOUND = "REQUEST_NOT_FOUND"
    MODEL_TIMEOUT = "MODEL_TIMEOUT"
    MODEL_UNAVAILABLE = "MODEL_UNAVAILABLE"
    RATE_LIMITED = "RATE_LIMITED"
    INTERNAL_ERROR = "INTERNAL_ERROR"


ERROR_MESSAGES: dict[ErrorCode, str] = {
    ErrorCode.INVALID_MESSAGE: "消息格式不合法",
    ErrorCode.UNSUPPORTED_VERSION: "协议版本不支持",
    ErrorCode.INVALID_INPUT: "输入为空或过长",
    ErrorCode.SESSION_BUSY: "会话正在生成，请稍后再试",
    ErrorCode.DUPLICATE_REQUEST: "请求标识已使用",
    ErrorCode.REQUEST_NOT_FOUND: "取消目标不存在",
    ErrorCode.MODEL_TIMEOUT: "模型回复超时，请重新发送",
    ErrorCode.MODEL_UNAVAILABLE: "模型服务不可用，请稍后再试",
    ErrorCode.RATE_LIMITED: "请求过于频繁或会话数量已达上限，请稍后再试",
    ErrorCode.INTERNAL_ERROR: "服务内部错误，请稍后再试",
}

RETRYABLE_ERRORS: frozenset[ErrorCode] = frozenset(
    {
        ErrorCode.SESSION_BUSY,
        ErrorCode.MODEL_TIMEOUT,
        ErrorCode.MODEL_UNAVAILABLE,
        ErrorCode.RATE_LIMITED,
        ErrorCode.INTERNAL_ERROR,
    }
)


def is_retryable(code: ErrorCode) -> bool:
    return code in RETRYABLE_ERRORS


class ProtocolError(Exception):
    """可直接转换为客户端 error 帧的协议错误。"""

    def __init__(
        self,
        code: ErrorCode,
        *,
        scope: ErrorScope = "message",
        session_id: str | None = None,
        request_id: str | None = None,
        message: str | None = None,
        close_after: bool = False,
    ) -> None:
        self.code = code
        self.scope = scope
        self.session_id = session_id
        self.request_id = request_id
        self.message = message or ERROR_MESSAGES[code]
        self.close_after = close_after
        super().__init__(self.message)
