"""命令行入口参数校验测试。"""

import os
import subprocess
import sys
import unittest
from pathlib import Path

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


if __name__ == "__main__":
    unittest.main()
