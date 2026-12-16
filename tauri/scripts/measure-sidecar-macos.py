"""Time a Tauri-managed packaged sidecar, including any automatic restarts."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time
import urllib.request

CONFIG = """[model]
base_url = "http://127.0.0.1:1"
model = "local-measurement"
api_key = "unused"
timeout_seconds = 60
context_window = 32768
max_output_tokens = 1024

[logging]
level = "INFO"
"""


def children(pid):
    # Read arguments only for our child processes, and never persist their command lines.
    output = subprocess.run(["pgrep", "-P", str(pid), "-x", "ai_service"],
                            capture_output=True, text=True)
    return {int(child) for child in output.stdout.split()}


def measure(binary, run):
    http = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    with tempfile.TemporaryDirectory() as home:
        directory = Path(home) / "Library/Application Support/Lingban"
        directory.mkdir(parents=True)
        (directory / "settings.conf").write_text(CONFIG)
        start = time.monotonic()
        app = subprocess.Popen([binary], env=dict(os.environ, HOME=home))
        attempts = {}
        tracked = set()
        result = dict(run=run, attempts=[], ready=None)
        try:
            while time.monotonic() - start < 95 and app.poll() is None:
                for pid in children(app.pid):
                    if pid not in attempts:
                        cmd = subprocess.run(["ps", "-p", str(pid), "-o", "command="],
                                             capture_output=True, text=True).stdout
                        match = re.search(r"--port\s+(\d+)", cmd)
                        if not match:
                            continue
                        attempts[pid] = int(match[1])
                        result["attempts"].append(round(time.monotonic() - start, 3))
                        tracked.add(pid)
                    tracked.update(children(pid))
                    try:
                        with http.open(f"http://127.0.0.1:{attempts[pid]}/health", timeout=.3) as response:
                            if response.status == 200:
                                result["ready"] = round(time.monotonic() - start, 3)
                                break
                    except (OSError, TimeoutError):
                        pass
                if result["ready"] is not None:
                    time.sleep(.6)  # let the supervisor complete its own health poll
                    break
                time.sleep(.15)
        finally:
            if app.poll() is None:
                subprocess.run(["osascript", "-l", "JavaScript", "-e",
                                f'ObjC.import("AppKit"); $.NSRunningApplication.runningApplicationWithProcessIdentifier({app.pid}).terminate'],
                               check=True, stdout=subprocess.DEVNULL)
                app.wait(timeout=15)
        result["exit"] = app.returncode
        result["remaining"] = sum(subprocess.run(["ps", "-p", str(pid), "-o", "comm="],
                                  capture_output=True, text=True).stdout.strip().endswith("ai_service")
                                  for pid in tracked)
        print(json.dumps(result), flush=True)
        if not attempts or result["remaining"] or app.returncode:
            raise RuntimeError("未识别到单文件服务，或应用未正常退出")
        return result["ready"] is not None


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("--runs", type=int, default=3)
    args = parser.parse_args()
    if not args.binary.is_file() or not args.binary.with_name("ai_service").is_file():
        parser.error("需要无打包 Release 客户端和同目录的单文件服务")
    if subprocess.run(["pgrep", "-x", "lingban"], stdout=subprocess.DEVNULL).returncode == 0:
        parser.error("请先退出灵伴")
    results = [measure(args.binary.resolve(), i + 1) for i in range(args.runs)]
    if not all(results):
        raise SystemExit("部分启动未能通过探活")
