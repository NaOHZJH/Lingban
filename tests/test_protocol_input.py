"""协议输入边界回归测试：深层 JSON 与二进制帧。"""

import tempfile
import unittest
from pathlib import Path

from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect

from ai_service.app import create_app
from ai_service.llm.mock import MockLLM
from ai_service.paths import resolve_paths
from ai_service.protocol.errors import ErrorCode, ProtocolError
from ai_service.protocol.models import parse_client_message
from test_config import VALID


class DeepJsonTest(unittest.TestCase):
    def test_deeply_nested_json_is_invalid_message(self) -> None:
        raw = "[" * 10_000 + "]" * 10_000
        with self.assertRaises(ProtocolError) as caught:
            parse_client_message(raw)
        self.assertEqual(caught.exception.code, ErrorCode.INVALID_MESSAGE)
        self.assertFalse(caught.exception.close_after)


class BinaryFrameTest(unittest.TestCase):
    def test_binary_frame_closes_with_1003(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            paths = resolve_paths(data_dir=Path(temporary))
            paths.config.write_text(VALID, encoding="utf-8")
            app = create_app(paths, llm=MockLLM(delay=0))
            with TestClient(app) as client:
                with client.websocket_connect("/ws") as websocket:
                    websocket.send_bytes(b"\x00\x01")
                    with self.assertRaises(WebSocketDisconnect) as caught:
                        websocket.receive_json()
                    self.assertEqual(caught.exception.code, 1003)


if __name__ == "__main__":
    unittest.main()
