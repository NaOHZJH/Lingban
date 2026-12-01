#!/usr/bin/env python3
"""Run the C++ CLI against the repository's mock Python backend.

This script only uses the mock backend and a temporary synthetic config. It
does not read real credentials and is not part of the client distribution.

Example:
    python src/client/tests/run_integration.py \
        --cli src/client/build/Debug/desktop_pet_ws_cli.exe
"""

import argparse
import os
import socket
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
# Local health checks must not be redirected through an environment proxy.
HEALTH_OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def backend_env() -> dict[str, str]:
    env = os.environ.copy()
    existing = env.get("PYTHONPATH")
    source = str(ROOT / "src")
    env["PYTHONPATH"] = source if not existing else source + os.pathsep + existing
    return env


def stop_backend(process: subprocess.Popen) -> None:
    if os.name == "nt":
        # The Windows venv redirector may own a Python child. Stop the test's
        # entire process tree before releasing temporary files.
        subprocess.run(["taskkill", "/PID", str(process.pid), "/T", "/F"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       timeout=10, check=False)
    else:
        process.terminate()

class IntegrationTest(unittest.TestCase):
    cli: str
    tempdir: tempfile.TemporaryDirectory
    log_path: Path
    log_file: object
    process: subprocess.Popen
    port: int
    unused_port: int

    @classmethod
    def setUpClass(cls) -> None:
        cls.tempdir = tempfile.TemporaryDirectory(prefix="desktop_pet_it_")
        root = Path(cls.tempdir.name)
        cls.port = free_port()
        cls.unused_port = free_port()
        while cls.unused_port == cls.port:
            cls.unused_port = free_port()
        cls.log_path = root / "backend.log"
        cls.log_file = cls.log_path.open("w", encoding="utf-8")

        config = root / "config.toml"
        config.write_text(
            "\n".join(
                [
                    "[model]",
                    'base_url = "http://127.0.0.1:9/v1"',
                    'model = "integration-placeholder"',
                    'api_key = "integration-placeholder-not-a-key"',
                    "timeout_seconds = 10",
                    "",
                    "[logging]",
                    'level = "WARNING"',
                    "",
                ]
            ),
            encoding="utf-8",
        )

        cls.process = subprocess.Popen(
            [
                sys.executable,
                "-m",
                "ai_service",
                "--port",
                str(cls.port),
                "--mock",
                "--config",
                str(config),
                "--data-dir",
                str(root),
            ],
            cwd=ROOT,
            env=backend_env(),
            stdout=cls.log_file,
            stderr=subprocess.STDOUT,
        )
        try:
            cls._wait_ready()
        except Exception:
            if cls.process.poll() is None:
                stop_backend(cls.process)
            try:
                cls.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                cls.process.kill()
                cls.process.wait(timeout=5)
            cls.log_file.close()
            cls.tempdir.cleanup()
            raise

    @classmethod
    def _backend_log(cls) -> str:
        try:
            cls.log_file.flush()
            return cls.log_path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            return ""

    @classmethod
    def _wait_ready(cls) -> None:
        deadline = time.monotonic() + 20
        url = f"http://127.0.0.1:{cls.port}/health"
        while time.monotonic() < deadline:
            if cls.process.poll() is not None:
                raise RuntimeError(
                    "mock backend exited before becoming ready:\n" + cls._backend_log()
                )
            try:
                with HEALTH_OPENER.open(url, timeout=0.5) as response:
                    if response.status == 200:
                        return
            except (OSError, urllib.error.URLError):
                pass
            time.sleep(0.05)
        raise RuntimeError("mock backend did not become ready:\n" + cls._backend_log())

    @classmethod
    def tearDownClass(cls) -> None:
        if cls.process.poll() is None:
            stop_backend(cls.process)
        try:
            cls.process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            cls.process.kill()
            cls.process.wait(timeout=5)
        cls.log_file.close()
        cls.tempdir.cleanup()

    def run_cli(self, *args: str, port: int | None = None) -> subprocess.CompletedProcess:
        command = [
            self.cli,
            "--host",
            "127.0.0.1",
            "--port",
            str(self.port if port is None else port),
            *args,
        ]
        return subprocess.run(
            command,
            cwd=ROOT,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=30,
        )

    def combined_output(self, result: subprocess.CompletedProcess) -> str:
        return (result.stdout or "") + (result.stderr or "")

    def test_completed_reply(self) -> None:
        result = self.run_cli(
            "--text", "今天工作有点累", "--session", "it_completed"
        )
        output = self.combined_output(result)
        self.assertEqual(result.returncode, 0, output + "\n" + self._backend_log())
        self.assertIn("[connected]", output)
        self.assertIn("我听到了", output)
        self.assertIn("[emotion] sad", output)
        self.assertIn("[done] completed", output)

    def test_cancel_mid_stream(self) -> None:
        result = self.run_cli(
            "--text",
            "你好，请慢慢说，我想多听一会儿",
            "--session",
            "it_cancel",
            "--cancel-after-ms",
            "50",
        )
        output = self.combined_output(result)
        self.assertEqual(result.returncode, 0, output + "\n" + self._backend_log())
        self.assertIn("[cancel] sent", output)
        self.assertIn("[done] cancelled", output)

    def test_connection_refused(self) -> None:
        result = self.run_cli(
            "--text", "hello", "--session", "it_refused", port=self.unused_port
        )
        output = self.combined_output(result)
        self.assertNotEqual(result.returncode, 0, output)
        self.assertIn("[disconnected]", output)
        self.assertIn("connect failed", output)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--cli",
        required=True,
        help="path to the built desktop_pet_ws_cli executable",
    )
    args = parser.parse_args()

    cli = Path(args.cli)
    if not cli.is_file():
        parser.error(f"CLI executable not found: {cli}")

    IntegrationTest.cli = str(cli.resolve())
    suite = unittest.TestLoader().loadTestsFromTestCase(IntegrationTest)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
