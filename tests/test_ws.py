"""WebSocket 端到端测试。"""

import json
import tempfile
import time
import unittest
from collections.abc import AsyncIterator
from contextlib import contextmanager
from pathlib import Path

from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect

from ai_service.app import create_app
from ai_service.llm.base import ChatMessage, LLMChunk
from ai_service.llm.mock import MockLLM
from ai_service.paths import resolve_paths
from ai_service.protocol.models import Emotion, PROTOCOL_VERSION
from test_config import VALID


def user_frame(
    text: str = "你好",
    *,
    session_id: str = "sess_1",
    request_id: str = "req_1",
) -> dict:
    return {
        "protocol_version": PROTOCOL_VERSION,
        "session_id": session_id,
        "request_id": request_id,
        "type": "user_message",
        "payload": {"text": text},
    }


def cancel_frame(*, session_id: str = "sess_1", request_id: str = "req_1") -> dict:
    return {
        "protocol_version": PROTOCOL_VERSION,
        "session_id": session_id,
        "request_id": request_id,
        "type": "cancel",
        "payload": {},
    }


class TextOnlyLLM:
    def __init__(self, text: str = "只有文本") -> None:
        self.text = text

    async def stream(self, messages: list[ChatMessage]) -> AsyncIterator[LLMChunk]:
        yield LLMChunk(text=self.text)


class RecordingLLM:
    def __init__(self, reply: str = "记录回复") -> None:
        self.reply = reply
        self.calls: list[list[ChatMessage]] = []

    async def stream(self, messages: list[ChatMessage]) -> AsyncIterator[LLMChunk]:
        self.calls.append(list(messages))
        yield LLMChunk(text=self.reply)
        yield LLMChunk(emotion=Emotion.NEUTRAL)


class WebSocketTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)

    @contextmanager
    def client_for(self, llm, config_text: str = VALID):
        paths = resolve_paths(data_dir=Path(self.temp.name))
        paths.config.write_text(config_text, encoding="utf-8")
        app = create_app(paths, llm=llm)
        with TestClient(app) as client:
            yield app, client

    def receive_until(self, websocket, predicate) -> list[dict]:
        frames = []
        while True:
            frame = websocket.receive_json()
            frames.append(frame)
            if predicate(frame):
                return frames

    def receive_terminal(self, websocket) -> list[dict]:
        return self.receive_until(websocket, lambda frame: frame["type"] in {"done", "error"})

    def test_streaming_reply(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("你好"))
                frames = self.receive_terminal(websocket)

                self.assertEqual(frames[-1]["type"], "done")
                self.assertEqual(frames[-1]["payload"]["status"], "completed")
                deltas = [frame for frame in frames if frame["type"] == "text_delta"]
                self.assertTrue(deltas)
                self.assertEqual([frame["payload"]["seq"] for frame in deltas], list(range(len(deltas))))
                emotions = [frame for frame in frames if frame["type"] == "emotion"]
                self.assertEqual(len(emotions), 1)
                self.assertEqual(emotions[0]["payload"]["value"], "neutral")
                self.assertGreater(frames.index(emotions[0]), frames.index(deltas[-1]))
                self.assertTrue(
                    all(
                        frame["session_id"] == "sess_1" and frame["request_id"] == "req_1"
                        for frame in frames
                    )
                )

                session = app.state.sessions.get("sess_1")
                self.assertIsNotNone(session)
                self.assertEqual(len(session.messages), 2)
                self.assertEqual(session.messages[0].content, "你好")
                self.assertTrue(session.messages[1].content.startswith("我听到了：你好"))

    def test_cancel_then_new_request(self) -> None:
        with self.client_for(MockLLM(delay=0.05)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("讲一个长故事", request_id="req_1"))
                first = websocket.receive_json()
                self.assertEqual(first["type"], "text_delta")

                websocket.send_json(cancel_frame(request_id="req_1"))
                frames = self.receive_terminal(websocket)
                self.assertEqual(frames[-1]["type"], "done")
                self.assertEqual(frames[-1]["payload"]["status"], "cancelled")

                session = app.state.sessions.get("sess_1")
                self.assertIsNotNone(session)
                self.assertEqual(session.messages, [])

                websocket.send_json(user_frame("你好", request_id="req_2"))
                second_frames = self.receive_terminal(websocket)
                self.assertEqual(second_frames[-1]["payload"]["status"], "completed")

    def test_invalid_json_keeps_connection(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_text("{")
                error = websocket.receive_json()
                self.assertEqual(error["type"], "error")
                self.assertEqual(error["payload"]["code"], "INVALID_MESSAGE")
                self.assertIsNone(error["session_id"])
                self.assertIsNone(error["request_id"])

                websocket.send_json(user_frame())
                frames = self.receive_terminal(websocket)
                self.assertEqual(frames[-1]["payload"]["status"], "completed")

    def test_unsupported_version_closes_connection(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                frame = user_frame()
                frame["protocol_version"] = "9.9"
                websocket.send_json(frame)
                error = websocket.receive_json()
                self.assertEqual(error["payload"]["code"], "UNSUPPORTED_VERSION")
                with self.assertRaises(WebSocketDisconnect):
                    websocket.receive_json()

    def test_session_busy(self) -> None:
        with self.client_for(MockLLM(delay=0.1)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("第一轮", request_id="req_1"))
                first = websocket.receive_json()
                self.assertEqual(first["type"], "text_delta")

                websocket.send_json(user_frame("第二轮", request_id="req_2"))
                seen_busy = False
                seen_done = False
                while not (seen_busy and seen_done):
                    frame = websocket.receive_json()
                    if frame["type"] == "error" and frame["payload"]["code"] == "SESSION_BUSY":
                        seen_busy = True
                        self.assertEqual(frame["payload"]["scope"], "message")
                        self.assertTrue(frame["payload"]["retryable"])
                        self.assertEqual(frame["request_id"], "req_2")
                    if frame["type"] == "done" and frame["request_id"] == "req_1":
                        seen_done = True

    def test_duplicate_request(self) -> None:
        with self.client_for(MockLLM(delay=0.1)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("第一轮", request_id="req_1"))
                websocket.send_json(user_frame("重复", request_id="req_1"))

                seen_duplicate = False
                seen_done = False
                while not (seen_duplicate and seen_done):
                    frame = websocket.receive_json()
                    if frame["type"] == "error" and frame["payload"]["code"] == "DUPLICATE_REQUEST":
                        seen_duplicate = True
                        self.assertEqual(frame["payload"]["scope"], "message")
                        self.assertFalse(frame["payload"]["retryable"])
                    if frame["type"] == "done" and frame["request_id"] == "req_1":
                        seen_done = True

    def test_duplicate_after_completion(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("第一轮", request_id="req_1"))
                self.receive_terminal(websocket)

                websocket.send_json(user_frame("重复", request_id="req_1"))
                error = websocket.receive_json()
                self.assertEqual(error["payload"]["code"], "DUPLICATE_REQUEST")

                websocket.send_json(user_frame("新一轮", request_id="req_2"))
                frames = self.receive_terminal(websocket)
                self.assertEqual(frames[-1]["payload"]["status"], "completed")

    def test_cancel_ended_request_is_ignored(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("第一轮", request_id="req_1"))
                self.receive_terminal(websocket)

                websocket.send_json(cancel_frame(request_id="req_1"))
                websocket.send_json(user_frame("新一轮", request_id="req_2"))
                frames = self.receive_terminal(websocket)
                self.assertFalse(any(frame["type"] == "error" for frame in frames))
                self.assertEqual(frames[-1]["payload"]["status"], "completed")

    def test_emotion_missing_defaults_to_neutral(self) -> None:
        with self.client_for(TextOnlyLLM("只有文本")) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame())
                frames = self.receive_terminal(websocket)
                emotions = [frame for frame in frames if frame["type"] == "emotion"]
                self.assertEqual(len(emotions), 1)
                self.assertEqual(emotions[0]["payload"]["value"], "neutral")
                delta_indexes = [index for index, frame in enumerate(frames) if frame["type"] == "text_delta"]
                self.assertGreater(frames.index(emotions[0]), delta_indexes[-1])

    def test_multi_turn_context(self) -> None:
        llm = RecordingLLM()
        with self.client_for(llm) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("第一问", request_id="req_1"))
                self.receive_terminal(websocket)
                websocket.send_json(user_frame("第二问", request_id="req_2"))
                self.receive_terminal(websocket)

                self.assertEqual(len(llm.calls), 2)
                second = llm.calls[1]
                self.assertEqual([message.role for message in second], ["system", "user", "assistant", "user"])
                self.assertIn("灵伴", second[0].content)
                self.assertEqual(second[1].content, "第一问")
                self.assertEqual(second[2].content, "记录回复")
                self.assertEqual(second[3].content, "第二问")

    def test_timeout_returns_request_error(self) -> None:
        config = VALID + "timeout_seconds=0.05\n"
        with self.client_for(MockLLM(delay=0.2), config) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame())
                frames = self.receive_terminal(websocket)
                self.assertEqual(frames[-1]["type"], "error")
                self.assertEqual(frames[-1]["payload"]["code"], "MODEL_TIMEOUT")
                self.assertEqual(frames[-1]["payload"]["scope"], "request")
                self.assertTrue(frames[-1]["payload"]["retryable"])

                session = app.state.sessions.get("sess_1")
                self.assertIsNotNone(session)
                self.assertEqual(session.messages, [])
                self.assertIsNone(session.active_request_id)

    def test_rejected_input_does_not_create_session(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("   ", session_id="sess_x", request_id="req_x"))
                error = websocket.receive_json()
                self.assertEqual(error["payload"]["code"], "INVALID_INPUT")
                self.assertIsNone(app.state.sessions.get("sess_x"))

                websocket.send_json(cancel_frame(session_id="sess_x", request_id="req_x"))
                error = websocket.receive_json()
                self.assertEqual(error["payload"]["code"], "REQUEST_NOT_FOUND")
                self.assertIsNone(app.state.sessions.get("sess_x"))

    def test_disconnect_cancels_owned_request(self) -> None:
        with self.client_for(MockLLM(delay=0.05)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("讲一个长故事"))
                first = websocket.receive_json()
                self.assertEqual(first["type"], "text_delta")

            deadline = time.monotonic() + 2
            while time.monotonic() < deadline:
                session = app.state.sessions.get("sess_1")
                if len(app.state.requests) == 0 and session is not None and session.active_request_id is None:
                    break
                time.sleep(0.01)

            self.assertEqual(len(app.state.requests), 0)
            session = app.state.sessions.get("sess_1")
            self.assertIsNotNone(session)
            self.assertIsNone(session.active_request_id)
            self.assertEqual(session.messages, [])

    def _request_records(self) -> list[dict]:
        path = Path(self.temp.name) / "logs" / "requests.jsonl"
        if not path.exists():
            return []
        return [json.loads(line) for line in path.read_text(encoding="utf-8").strip().splitlines()]

    def test_completed_request_record_has_no_content(self) -> None:
        secret_input = "用户秘密输入ABC"
        secret_reply = "助手秘密回复XYZ"
        with self.client_for(TextOnlyLLM(secret_reply)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame(secret_input))
                self.receive_terminal(websocket)

        records = self._request_records()
        self.assertTrue(records)
        record = records[-1]
        self.assertEqual(record["session_id"], "sess_1")
        self.assertEqual(record["request_id"], "req_1")
        self.assertEqual(record["status"], "completed")
        self.assertIsNone(record["error_code"])
        self.assertIsNone(record["usage"])
        self.assertIsInstance(record["duration_ms"], int)
        self.assertEqual(record["input_chars"], len(secret_input))
        self.assertIsInstance(record["prompt_tokens_estimated"], int)
        self.assertGreater(record["prompt_tokens_estimated"], 0)

        raw = (Path(self.temp.name) / "logs" / "requests.jsonl").read_text(encoding="utf-8")
        self.assertNotIn(secret_input, raw)
        self.assertNotIn(secret_reply, raw)

    def test_failed_request_record(self) -> None:
        config = VALID + "timeout_seconds=0.05\n"
        with self.client_for(MockLLM(delay=0.2), config) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("会超时"))
                self.receive_terminal(websocket)

        records = self._request_records()
        self.assertTrue(records)
        self.assertEqual(records[-1]["status"], "failed")
        self.assertEqual(records[-1]["error_code"], "MODEL_TIMEOUT")

    def test_input_over_token_budget_rejected(self) -> None:
        # 预算 = 4096 - 1024 - 512 = 2560 token；8000 个汉字约 12000 token
        config = VALID + "context_window=4096\nmax_output_tokens=1024\n"
        with self.client_for(MockLLM(delay=0), config) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("字" * 8000, session_id="sess_big", request_id="req_big"))
                error = websocket.receive_json()
                self.assertEqual(error["type"], "error")
                self.assertEqual(error["payload"]["code"], "INVALID_INPUT")
                self.assertEqual(error["payload"]["scope"], "message")
                self.assertIsNone(app.state.sessions.get("sess_big"))

    def test_history_trimmed_to_token_budget(self) -> None:
        config = VALID + "context_window=4096\nmax_output_tokens=1024\n"
        llm = RecordingLLM()
        with self.client_for(llm, config) as (app, client):
            store = app.state.sessions
            session = store.create("sess_hist")
            for index in range(10):
                request_id = f"req_{index}"
                store.accept_request(session, request_id)
                store.commit_turn(
                    session,
                    request_id,
                    f"U{index}-" + "字" * 295,
                    "A" + "字" * 295,
                    "neutral",
                )

            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("继续", session_id="sess_hist", request_id="req_new"))
                frames = self.receive_terminal(websocket)
            self.assertEqual(frames[-1]["payload"]["status"], "completed")

            call = llm.calls[-1]
            self.assertEqual(call[0].role, "system")
            self.assertEqual(call[-1].content, "继续")
            joined = "".join(message.content for message in call)
            self.assertIn("U9-", joined)
            self.assertNotIn("U0-", joined)
            self.assertLess(len(call), 1 + 20 + 1)
            kept = call[1:-1]
            self.assertEqual(len(kept) % 2, 0)
            self.assertEqual([m.role for m in kept], ["user", "assistant"] * (len(kept) // 2))


if __name__ == "__main__":
    unittest.main()
