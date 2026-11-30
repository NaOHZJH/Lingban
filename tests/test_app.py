"""应用工厂、生命周期与健康检查测试。"""

import json
import tempfile
from pathlib import Path
from ai_service.paths import resolve_paths
from ai_service.config import ConfigurationError
from test_config import VALID
import unittest

from ai_service.app import create_app
from ai_service.llm.openai_compat import OpenAICompatibleLLM


async def asgi_get(app, path: str) -> tuple[int, bytes]:
    scope = {
        "type": "http",
        "asgi": {"version": "3.0"},
        "http_version": "1.1",
        "method": "GET",
        "scheme": "http",
        "path": path,
        "raw_path": path.encode(),
        "query_string": b"",
        "headers": [],
        "client": ("127.0.0.1", 12345),
        "server": ("127.0.0.1", 8000),
        "root_path": "",
    }
    sent: list[dict] = []

    async def receive() -> dict:
        return {"type": "http.request", "body": b"", "more_body": False}

    async def send(message: dict) -> None:
        sent.append(message)

    await app(scope, receive, send)
    status = next(m["status"] for m in sent if m["type"] == "http.response.start")
    body = b"".join(m.get("body", b"") for m in sent if m["type"] == "http.response.body")
    return status, body


class HealthTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.paths = resolve_paths(data_dir=Path(temporary.name))
        self.paths.config.write_text(VALID, encoding='utf-8')
        self.app = create_app(self.paths)

    async def test_invalid_config_never_ready(self):
        self.paths.config.unlink()
        with self.assertRaises(ConfigurationError):
            async with self.app.router.lifespan_context(self.app):
                self.fail('must not start')
        self.assertFalse(self.app.state.ready)

    async def test_not_ready_before_lifespan(self) -> None:
        self.assertFalse(self.app.state.ready)
        status, _ = await asgi_get(self.app, "/health")
        self.assertEqual(503, status)

    async def test_ready_during_lifespan_and_cleared_after(self) -> None:
        async with self.app.router.lifespan_context(self.app):
            self.assertTrue(self.app.state.ready)
            status, body = await asgi_get(self.app, "/health")
            self.assertEqual(200, status)
            self.assertEqual({"status": "ok"}, json.loads(body))
        self.assertFalse(self.app.state.ready)

    async def test_default_llm_is_openai_compatible(self) -> None:
        async with self.app.router.lifespan_context(self.app):
            self.assertIsInstance(self.app.state.llm, OpenAICompatibleLLM)


if __name__ == "__main__":
    unittest.main()
