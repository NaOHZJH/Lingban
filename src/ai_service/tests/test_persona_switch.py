"""HTTP 人格切换接口与 WebSocket 联动测试。"""

import json
import tempfile
import unittest
from collections.abc import AsyncIterator
from contextlib import contextmanager
from pathlib import Path

from fastapi.testclient import TestClient

from ai_service.api.persona import MAX_PERSONA_BODY_BYTES
from ai_service.app import create_app
from ai_service.core.context import minimal_input_tokens
from ai_service.llm.base import ChatMessage, LLMChunk
from ai_service.llm.mock import MockLLM
from ai_service.paths import resolve_paths
from ai_service.protocol.models import PROTOCOL_VERSION
from test_config import VALID


def persona_payload(
    persona_id: str = "custom",
    version: str = "2",
    system_prompt: str = "新人格正文",
) -> dict[str, str]:
    return {"id": persona_id, "version": version, "system_prompt": system_prompt}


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


class RecordingLLM:
    def __init__(self, reply: str = "记录回复") -> None:
        self.reply = reply
        self.calls: list[list[ChatMessage]] = []

    async def stream(self, messages: list[ChatMessage]) -> AsyncIterator[LLMChunk]:
        self.calls.append(list(messages))
        yield LLMChunk(text=self.reply)


class PersonaSwitchTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)

    @contextmanager
    def client_for(self, llm, config_text: str = VALID):
        paths = resolve_paths(data_dir=Path(self.temp.name))
        paths.config.write_text(config_text, encoding="utf-8")
        app = create_app(paths, llm=llm)
        app.state.control_enabled = True
        with TestClient(app) as client:
            yield app, client

    def receive_terminal(self, websocket) -> list[dict]:
        frames = []
        while True:
            frame = websocket.receive_json()
            frames.append(frame)
            if frame["type"] in {"done", "error"}:
                return frames

    def test_get_builtin_persona(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            response = client.get("/persona")
            self.assertEqual(response.status_code, 200)
            self.assertEqual(
                response.json(),
                {"persona_id": "lingban", "persona_version": "1"},
            )

    def test_switch_persona_clears_sessions_and_updates_new_sessions(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            app.state.sessions.create("sess_old")

            response = client.post(
                "/persona",
                json=persona_payload("custom", "2", "  新人格正文  "),
            )

            self.assertEqual(response.status_code, 200)
            self.assertEqual(
                response.json(),
                {
                    "status": "ok",
                    "persona_id": "custom",
                    "persona_version": "2",
                    "sessions_cleared": 1,
                },
            )
            self.assertEqual(len(app.state.sessions), 0)
            self.assertEqual(app.state.persona.persona_id, "custom")
            self.assertEqual(app.state.persona.version, "2")
            self.assertEqual(app.state.persona.system_prompt, "新人格正文")

            session = app.state.sessions.create("sess_new")
            self.assertEqual(session.persona_id, "custom")
            self.assertEqual(session.persona_version, "2")

            self.assertEqual(
                client.get("/persona").json(),
                {"persona_id": "custom", "persona_version": "2"},
            )

    def test_get_origin_header_returns_403(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            response = client.get("/persona", headers={"origin": "http://localhost:3000"})
            self.assertEqual(response.status_code, 403)

    def test_origin_header_returns_403_without_changes(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            app.state.sessions.create("sess_old")
            response = client.post(
                "/persona",
                json=persona_payload(),
                headers={"origin": "http://localhost:3000"},
            )
            self.assertEqual(response.status_code, 403)
            self.assertEqual(app.state.persona.persona_id, "lingban")
            self.assertEqual(len(app.state.sessions), 1)

    def test_not_ready_returns_503(self) -> None:
        app = create_app()
        app.state.control_enabled = True
        client = TestClient(app)
        try:
            self.assertEqual(client.get("/persona").status_code, 503)
            self.assertEqual(
                client.post("/persona", json=persona_payload()).status_code,
                503,
            )
        finally:
            client.close()

    def test_control_disabled_returns_503(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            app.state.control_enabled = False
            app.state.sessions.create("sess_old")

            self.assertEqual(client.get("/persona").status_code, 503)
            self.assertEqual(
                client.post("/persona", json=persona_payload()).status_code,
                503,
            )
            self.assertEqual(app.state.persona.persona_id, "lingban")
            self.assertEqual(len(app.state.sessions), 1)

    def test_invalid_bodies_return_400(self) -> None:
        invalid_bodies = [
            ("非法 JSON", b"{"),
            ("非法 UTF-8", b"\xff"),
            ("深层 JSON", b"[" * 2000 + b"]" * 2000),
            ("非对象", b"[]"),
            ("缺少字段", json.dumps({"id": "custom", "version": "2"}).encode()),
            (
                "未知字段",
                json.dumps({**persona_payload(), "extra": "x"}).encode(),
            ),
            (
                "字段类型错误",
                json.dumps({**persona_payload(), "id": 1}).encode(),
            ),
            (
                "非法 id",
                json.dumps(persona_payload(persona_id="bad id")).encode(),
            ),
            (
                "空 prompt",
                json.dumps(persona_payload(system_prompt="   ")).encode(),
            ),
            (
                "NUL prompt",
                json.dumps(persona_payload(system_prompt="a\u0000b")).encode(),
            ),
            (
                "重复键",
                b'{"id":"a","id":"b","version":"1","system_prompt":"p"}',
            ),
        ]
        with self.client_for(MockLLM(delay=0)) as (app, client):
            for label, body in invalid_bodies:
                with self.subTest(label=label):
                    response = client.post(
                        "/persona",
                        content=body,
                        headers={"content-type": "application/json"},
                    )
                    self.assertEqual(response.status_code, 400)
            self.assertEqual(app.state.persona.persona_id, "lingban")
            self.assertEqual(len(app.state.sessions), 0)

    def test_oversized_body_returns_413(self) -> None:
        with self.client_for(MockLLM(delay=0)) as (app, client):
            body = (
                b'{"id":"custom","version":"2","system_prompt":"'
                + b"a" * MAX_PERSONA_BODY_BYTES
                + b'"}'
            )
            self.assertGreater(len(body), MAX_PERSONA_BODY_BYTES)
            response = client.post(
                "/persona",
                content=body,
                headers={"content-type": "application/json"},
            )
            self.assertEqual(response.status_code, 413)
            self.assertEqual(app.state.persona.persona_id, "lingban")

    def test_prompt_over_budget_returns_422(self) -> None:
        config = VALID + "context_window=4096\nmax_output_tokens=1024\n"
        with self.client_for(MockLLM(delay=0), config) as (app, client):
            prompt = "字" * 2000
            estimated = minimal_input_tokens(prompt, "")
            response = client.post(
                "/persona",
                json=persona_payload(system_prompt=prompt),
            )
            self.assertEqual(response.status_code, 422)
            detail = response.json()["detail"]
            self.assertIn(str(estimated), detail)
            self.assertIn(str(app.state.context_budget.prompt_tokens), detail)
            self.assertEqual(app.state.persona.persona_id, "lingban")

    def test_in_flight_request_returns_409_without_changes(self) -> None:
        with self.client_for(MockLLM(delay=0.2, chunk_size=1000)) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("进行中", request_id="req_1"))
                first = websocket.receive_json()
                self.assertEqual(first["type"], "text_delta")
                self.assertEqual(len(app.state.requests), 1)

                response = client.post("/persona", json=persona_payload())

                self.assertEqual(response.status_code, 409)
                self.assertEqual(app.state.persona.persona_id, "lingban")
                session = app.state.sessions.get("sess_1")
                self.assertIsNotNone(session)
                self.assertEqual(session.persona_id, "lingban")

                self.receive_terminal(websocket)

            # 在途请求结束后可以正常切换
            response = client.post("/persona", json=persona_payload())
            self.assertEqual(response.status_code, 200)
            self.assertEqual(response.json()["sessions_cleared"], 1)

    def test_websocket_uses_new_persona_after_switch(self) -> None:
        llm = RecordingLLM()
        with self.client_for(llm) as (app, client):
            with client.websocket_connect("/ws") as websocket:
                websocket.send_json(user_frame("第一问", request_id="req_1"))
                self.receive_terminal(websocket)
                self.assertIn("灵伴", llm.calls[0][0].content)

                response = client.post(
                    "/persona",
                    json=persona_payload("custom", "2", "全新人格提示词"),
                )
                self.assertEqual(response.status_code, 200)
                self.assertEqual(response.json()["sessions_cleared"], 1)

                websocket.send_json(user_frame("第二问", request_id="req_2"))
                self.receive_terminal(websocket)

            self.assertEqual(len(llm.calls), 2)
            self.assertEqual(llm.calls[1][0].content, "全新人格提示词")
            session = app.state.sessions.get("sess_1")
            self.assertIsNotNone(session)
            self.assertEqual(session.persona_id, "custom")
            self.assertEqual(session.persona_version, "2")
            self.assertEqual(
                [message.content for message in session.messages],
                ["第二问", "记录回复"],
            )


if __name__ == "__main__":
    unittest.main()
