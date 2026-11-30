"""文件日志与请求记录测试。"""

import json
import logging
import tempfile
import unittest
from pathlib import Path

from ai_service.config import prepare_directories
from ai_service.logging_setup import (
    APP_LOG_NAME,
    REQUEST_LOG_NAME,
    close_logging,
    configure_logging,
    request_log,
)
from ai_service.paths import resolve_paths


class LoggingSetupTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.paths = resolve_paths(data_dir=Path(self.temp.name))
        prepare_directories(self.paths)

    def _file_handlers(self, name: str) -> list[logging.Handler]:
        return [h for h in logging.getLogger(name).handlers if isinstance(h, logging.FileHandler)]

    def test_creates_files_and_respects_level(self) -> None:
        pairs = configure_logging(self.paths, "WARNING")
        self.addCleanup(close_logging, pairs)

        app_logger = logging.getLogger("ai_service")
        app_logger.info("这条 INFO 不应落盘")
        app_logger.warning("这条 WARNING 应落盘")

        text = (self.paths.logs / APP_LOG_NAME).read_text(encoding="utf-8")
        self.assertNotIn("不应落盘", text)
        self.assertIn("应落盘", text)

    def test_request_log_writes_json(self) -> None:
        pairs = configure_logging(self.paths, "INFO")
        self.addCleanup(close_logging, pairs)

        request_log(session_id="sess_1", request_id="req_1", status="completed", usage=None)
        lines = (self.paths.logs / REQUEST_LOG_NAME).read_text(encoding="utf-8").strip().splitlines()
        record = json.loads(lines[-1])
        self.assertEqual(record["session_id"], "sess_1")
        self.assertEqual(record["request_id"], "req_1")
        self.assertEqual(record["status"], "completed")
        self.assertIsNone(record["usage"])

    def test_idempotent_and_close(self) -> None:
        configure_logging(self.paths, "INFO")
        before = len(self._file_handlers("ai_service"))
        pairs = configure_logging(self.paths, "INFO")
        after = len(self._file_handlers("ai_service"))
        self.assertEqual(after, before)

        close_logging(pairs)
        self.assertEqual(self._file_handlers("ai_service"), [])
        self.assertEqual(self._file_handlers("ai_service.request"), [])


if __name__ == "__main__":
    unittest.main()
