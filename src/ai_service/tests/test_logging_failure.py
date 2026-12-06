"""日志 handler 创建失败时的回滚回归测试。"""

import logging
import tempfile
import unittest
from logging.handlers import RotatingFileHandler
from pathlib import Path
from unittest.mock import patch

from ai_service.config import prepare_directories
from ai_service.logging_setup import REQUEST_LOGGER, configure_logging
from ai_service.paths import resolve_paths


class LoggingFailureTest(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.paths = resolve_paths(data_dir=Path(temporary.name))
        prepare_directories(self.paths)
        self.addCleanup(self._close_leftovers)

    @staticmethod
    def _close_leftovers() -> None:
        for name in ("ai_service", REQUEST_LOGGER):
            logger = logging.getLogger(name)
            for handler in list(logger.handlers):
                if isinstance(handler, logging.FileHandler):
                    logger.removeHandler(handler)
                    handler.close()

    def test_second_handler_failure_rolls_back_first(self) -> None:
        created: list[RotatingFileHandler] = []

        def factory(*args, **kwargs):
            if created:
                raise PermissionError("无法创建第二个日志文件")
            handler = RotatingFileHandler(*args, **kwargs)
            created.append(handler)
            return handler

        with patch("ai_service.logging_setup.RotatingFileHandler", side_effect=factory):
            with self.assertRaises(PermissionError):
                configure_logging(self.paths, "INFO")

        self.assertEqual(len(created), 1)
        self.assertIsNone(created[0].stream)
        file_handlers = [h for h in logging.getLogger("ai_service").handlers if isinstance(h, logging.FileHandler)]
        self.assertEqual(file_handlers, [])
        request_handlers = [h for h in logging.getLogger(REQUEST_LOGGER).handlers if isinstance(h, logging.FileHandler)]
        self.assertEqual(request_handlers, [])


if __name__ == "__main__":
    unittest.main()
