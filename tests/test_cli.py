"""命令行入口参数校验测试。"""

import os
import socket
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from test_config import VALID

ROOT = Path(__file__).resolve().parents[1]


class CliArgumentTest(unittest.TestCase):
    def run_cli(self, *args: str) -> subprocess.CompletedProcess:
        env = {**os.environ, "PYTHONPATH": str(ROOT / "src")}
        return subprocess.run(
            [sys.executable, "-m", "ai_service", *args],
            cwd=ROOT,
            env=env,
            capture_output=True,
            text=True,
            timeout=60,
        )

    def test_missing_port_exits_nonzero(self) -> None:
        result = self.run_cli()
        self.assertEqual(2, result.returncode)
        self.assertIn("--port", result.stderr)

    def test_non_integer_port_exits_nonzero(self) -> None:
        result = self.run_cli("--port", "abc")
        self.assertEqual(2, result.returncode)

    def test_out_of_range_port_exits_nonzero(self) -> None:
        result = self.run_cli("--port", "70000")
        self.assertEqual(2, result.returncode)

    def test_help_lists_config_and_character_card(self) -> None:
        result = self.run_cli("--help")
        self.assertEqual(0, result.returncode)
        self.assertIn("--config", result.stdout)
        self.assertIn("--character-card", result.stdout)

    def test_relative_character_card_exits_nonzero(self) -> None:
        result = self.run_cli("--port", "8000", "--character-card", "relative/card.json")
        self.assertEqual(2, result.returncode)
        self.assertIn("--character-card", result.stderr)

    def test_missing_character_card_fails_startup(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "config.toml").write_text(VALID, encoding="utf-8")
            with socket.socket() as probe:
                probe.bind(("127.0.0.1", 0))
                port = probe.getsockname()[1]
            result = self.run_cli(
                "--port",
                str(port),
                "--data-dir",
                str(root),
                "--mock",
                "--character-card",
                str(root / "missing-card.json"),
            )
        self.assertNotEqual(0, result.returncode)
        self.assertIn("--character-card", result.stderr)


if __name__ == "__main__":
    unittest.main()
