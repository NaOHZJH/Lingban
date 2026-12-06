"""协议解析、校验与帧构造测试。"""

import json
import unittest

from ai_service.protocol.errors import ErrorCode, ProtocolError, is_retryable
from ai_service.protocol.models import (
    MAX_TEXT_CHARS,
    PROTOCOL_VERSION,
    Emotion,
    MessageType,
    done_frame,
    emotion_frame,
    error_frame,
    parse_client_message,
    text_delta_frame,
)


def user_frame(
    text: str = "你好",
    *,
    session_id: str = "sess_1",
    request_id: str = "req_1",
    version: str = PROTOCOL_VERSION,
) -> dict:
    return {
        "protocol_version": version,
        "session_id": session_id,
        "request_id": request_id,
        "type": "user_message",
        "payload": {"text": text},
    }


class ParseTest(unittest.TestCase):
    def test_user_message_is_stripped(self) -> None:
        message = parse_client_message(json.dumps(user_frame("  你好  ")))
        self.assertEqual(message.type, MessageType.USER_MESSAGE)
        self.assertEqual(message.session_id, "sess_1")
        self.assertEqual(message.request_id, "req_1")
        self.assertEqual(message.text, "你好")

    def test_cancel(self) -> None:
        frame = user_frame()
        frame["type"] = "cancel"
        frame["payload"] = {}
        message = parse_client_message(json.dumps(frame))
        self.assertEqual(message.type, MessageType.CANCEL)

    def test_invalid_json(self) -> None:
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message("{")
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_MESSAGE)
        self.assertIsNone(caught.exception.session_id)
        self.assertIsNone(caught.exception.request_id)

    def test_unsupported_version(self) -> None:
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(json.dumps(user_frame(version="9.9")))
        error = caught.exception
        self.assertEqual(error.code, ErrorCode.UNSUPPORTED_VERSION)
        self.assertTrue(error.close_after)
        self.assertEqual(error.session_id, "sess_1")
        self.assertEqual(error.request_id, "req_1")

    def test_missing_version(self) -> None:
        frame = user_frame()
        del frame["protocol_version"]
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(json.dumps(frame))
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_MESSAGE)

    def test_unknown_top_level_field(self) -> None:
        frame = user_frame()
        frame["extra"] = "value"
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(json.dumps(frame))
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_MESSAGE)

    def test_unknown_payload_field(self) -> None:
        frame = user_frame()
        frame["payload"]["extra"] = "value"
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(json.dumps(frame))
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_MESSAGE)

    def test_persona_override_payload_is_rejected(self) -> None:
        frame = user_frame()
        frame["payload"]["system_prompt"] = "覆盖人格"
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(json.dumps(frame))
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_MESSAGE)

    def test_invalid_session_id_is_not_echoed(self) -> None:
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(json.dumps(user_frame(session_id="bad id")))
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_MESSAGE)
        self.assertIsNone(caught.exception.session_id)
        self.assertEqual(caught.exception.request_id, "req_1")

    def test_empty_text(self) -> None:
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(json.dumps(user_frame("   ")))
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_INPUT)

    def test_too_long_text(self) -> None:
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(json.dumps(user_frame("a" * (MAX_TEXT_CHARS + 1))))
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_INPUT)

    def test_cancel_payload_must_be_empty(self) -> None:
        frame = user_frame()
        frame["type"] = "cancel"
        frame["payload"] = {"extra": 1}
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(json.dumps(frame))
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_MESSAGE)

    def test_server_only_type_from_client(self) -> None:
        frame = user_frame()
        frame["type"] = "done"
        frame["payload"] = {"status": "completed"}
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(json.dumps(frame))
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_MESSAGE)


class FrameTest(unittest.TestCase):
    def test_error_frame_with_null_ids(self) -> None:
        frame = error_frame(
            ProtocolError(ErrorCode.INVALID_MESSAGE, scope="message", message="bad")
        )
        self.assertEqual(frame["protocol_version"], PROTOCOL_VERSION)
        self.assertIsNone(frame["session_id"])
        self.assertIsNone(frame["request_id"])
        self.assertEqual(frame["type"], "error")
        self.assertEqual(frame["payload"]["code"], "INVALID_MESSAGE")
        self.assertEqual(frame["payload"]["message"], "bad")
        self.assertFalse(frame["payload"]["retryable"])
        self.assertEqual(frame["payload"]["scope"], "message")

    def test_retryable_mapping(self) -> None:
        self.assertTrue(is_retryable(ErrorCode.SESSION_BUSY))
        self.assertTrue(is_retryable(ErrorCode.MODEL_TIMEOUT))
        self.assertTrue(is_retryable(ErrorCode.MODEL_UNAVAILABLE))
        self.assertTrue(is_retryable(ErrorCode.RATE_LIMITED))
        self.assertTrue(is_retryable(ErrorCode.INTERNAL_ERROR))
        self.assertFalse(is_retryable(ErrorCode.INVALID_MESSAGE))
        self.assertFalse(is_retryable(ErrorCode.INVALID_INPUT))
        self.assertFalse(is_retryable(ErrorCode.DUPLICATE_REQUEST))
        self.assertFalse(is_retryable(ErrorCode.REQUEST_NOT_FOUND))
        self.assertFalse(is_retryable(ErrorCode.UNSUPPORTED_VERSION))

    def test_server_frames(self) -> None:
        delta = text_delta_frame("sess_1", "req_1", 0, "你")
        self.assertEqual(delta["payload"], {"seq": 0, "text": "你"})
        emotion = emotion_frame("sess_1", "req_1", "happy")
        self.assertEqual(emotion["payload"], {"value": "happy"})
        done = done_frame("sess_1", "req_1", "completed")
        self.assertEqual(done["payload"], {"status": "completed"})

    def test_emotion_normalize(self) -> None:
        self.assertEqual(Emotion.normalize("happy"), Emotion.HAPPY)
        self.assertEqual(Emotion.normalize("unknown"), Emotion.NEUTRAL)
        self.assertEqual(Emotion.normalize(None), Emotion.NEUTRAL)


if __name__ == "__main__":
    unittest.main()
