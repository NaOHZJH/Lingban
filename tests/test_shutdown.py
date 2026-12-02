"""POST /shutdown 关闭端点测试。"""

import tempfile
import unittest
from pathlib import Path

from fastapi.testclient import TestClient

from ai_service.app import create_app
from ai_service.llm.mock import MockLLM
from ai_service.paths import resolve_paths
from test_config import VALID


class ShutdownTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.paths = resolve_paths(data_dir=Path(self.temp.name))
        self.paths.config.write_text(VALID, encoding="utf-8")
        self.app = create_app(self.paths, llm=MockLLM(delay=0))
        self.calls: list[bool] = []
        self.app.state.request_shutdown = lambda: self.calls.append(True)

    def test_shutdown_requests_exit(self) -> None:
        with TestClient(self.app) as client:
            response = client.post("/shutdown")
            self.assertEqual(200, response.status_code)
            self.assertEqual({"status": "shutting_down"}, response.json())
            self.assertEqual(1, len(self.calls))

    def test_shutdown_rejects_browser_origin(self) -> None:
        with TestClient(self.app) as client:
            response = client.post("/shutdown", headers={"origin": "https://evil.example"})
            self.assertEqual(403, response.status_code)
            self.assertEqual([], self.calls)

    def test_shutdown_without_callback_is_unavailable(self) -> None:
        self.app.state.request_shutdown = None
        with TestClient(self.app) as client:
            response = client.post("/shutdown")
            self.assertEqual(503, response.status_code)

    def test_shutdown_when_not_ready_is_unavailable(self) -> None:
        with TestClient(self.app) as client:
            self.app.state.ready = False
            response = client.post("/shutdown")
            self.assertEqual(503, response.status_code)
            self.assertEqual([], self.calls)

    def test_get_shutdown_not_allowed(self) -> None:
        with TestClient(self.app) as client:
            self.assertEqual(405, client.get("/shutdown").status_code)


if __name__ == "__main__":
    unittest.main()
