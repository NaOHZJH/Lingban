"""Run from tauri/ after cargo build. Measures the local dev client, no real model calls."""
import ctypes
import json
import os
import queue
import re
import statistics
import subprocess as sp
import sys
import tempfile
import threading
import time
from pathlib import Path

# macOS sys/resource.h, rusage_info_v0 (UUID + 10 uint64 fields).
libproc = ctypes.CDLL("/usr/lib/libproc.dylib")

def footprint(pids):
    total = 0
    for pid in pids:
        usage = (ctypes.c_uint64 * 12)()
        if libproc.proc_pid_rusage(pid, 0, ctypes.byref(usage)) != 0:
            return None
        total += usage[9]
    return total / 1048576

def processes():
    result = {}
    for line in sp.check_output(["ps", "-axo", "pid=,ppid=,time=,rss=,comm="], text=True).splitlines():
        pid, parent, cpu, rss, name = line.split(None, 4)
        if "WebKit" in name or name.endswith("/lingban") or "python" in name.lower():
            parts = cpu.split(":")
            seconds = sum(float(n) * 60**i for i, n in enumerate(reversed(parts)))
            result[int(pid)] = (int(parent), seconds, int(rss) / 1024, name.split("/")[-1])
    return result

def gpu():
    data = sp.check_output(["ioreg", "-r", "-c", "IOAccelerator", "-d", "1"], text=True)
    match = re.search(r'"Device Utilization %"=(\d+)', data)
    return int(match[1]) if match else None

def snapshot(app, webkit):
    rows = processes()
    selected = [r for pid, r in rows.items() if pid in webkit or pid == app.pid]
    side = [r for r in rows.values() if r[0] == app.pid]
    return dict(t=time.monotonic(), footprint=footprint(webkit | {app.pid}),
                main=rows[app.pid][1], cpu=sum(r[1] for r in selected), rss=sum(r[2] for r in selected),
                side=sum(r[2] for r in side), gpu=gpu(), count=len(selected))

def run(server, home, binary):
    events = queue.Queue()
    def collect():
        for line in server.stdout:
            if line.startswith("PERF "):
                events.put(json.loads(line[5:]))
    threading.Thread(target=collect, daemon=True).start()
    before = processes()
    baseline = []
    for _ in range(5):
        baseline.append(gpu())
        time.sleep(1)
    print("baseline GPU", baseline, flush=True)
    start = time.monotonic()
    app = sp.Popen([str(binary)], env=dict(os.environ, HOME=home))
    webkit = set()
    samples = []
    try:
        deadline = start + 240
        while app.poll() is None and time.monotonic() < deadline:
            try:
                event = events.get(timeout=1)
            except queue.Empty:
                if samples:
                    samples.append(snapshot(app, webkit))
                continue
            deadline = time.monotonic() + 240
            phase = event["phase"]
            if phase in ("loaded", "start", "pixels", "cycle") and not webkit:
                if phase == "loaded":
                    event["startup"] = time.monotonic() - start
                webkit = {pid for pid, row in processes().items() if pid not in before and "WebKit" in row[3]}
                event["webkit"] = len(webkit)
                if not webkit:
                    raise RuntimeError("未识别到 WebKit 进程，无法统计客户端总占用")
            if phase == "start":
                samples = [snapshot(app, webkit)]
            if phase == "end":
                last = snapshot(app, webkit)
                first = samples[0]
                samples.append(last)
                event["cpu"] = 100 * (last["cpu"] - first["cpu"]) / (last["t"] - first["t"])
                event["mainCPU"] = 100 * (last["main"] - first["main"]) / (last["t"] - first["t"])
                for key in ("rss", "side", "gpu", "footprint"):
                    values = [s[key] for s in samples if s[key] is not None]
                    if values:
                        event[key] = statistics.mean(values)
                event["rssPeak"] = max(s["rss"] for s in samples)
                event["processCounts"] = sorted(set(s["count"] for s in samples))
                if event["processCounts"] != [len(webkit) + 1]:
                    raise RuntimeError("采样期间客户端进程发生变化，请重新测试")
                samples = []
            if phase in ("cycle", "done"):
                stats = snapshot(app, webkit)
                if stats["count"] != len(webkit) + 1:
                    raise RuntimeError("采样进程发生变化")
                event.update(rss=stats["rss"], footprint=stats["footprint"], processes=stats["count"])
            print(json.dumps(event, ensure_ascii=False), flush=True)
            if phase == "done":
                return
            if phase == "error":
                raise RuntimeError(event)
        raise RuntimeError("测试中断或超时")
    finally:
        if app.poll() is None:
            sp.run(["osascript", "-l", "JavaScript", "-e",
                    f'ObjC.import("AppKit"); $.NSRunningApplication.runningApplicationWithProcessIdentifier({app.pid}).terminate'])
            app.wait(timeout=12)

if __name__ == "__main__":
    profile = "release" if "--release" in sys.argv else "debug"
    binary = Path("src-tauri/target") / profile / "lingban"
    if not binary.is_file():
        raise SystemExit(f"请先使用 cargo build 构建 {profile} 客户端")
    with tempfile.TemporaryDirectory() as home:
        server = sp.Popen(["node", "scripts/perf-server.mjs", *sys.argv[1:]], stdout=sp.PIPE, text=True, env=dict(os.environ, LINGBAN_PERF_TEMP=home))
        try:
            if server.stdout.readline().strip() != "READY":
                raise RuntimeError("Vite 启动失败")
            run(server, home, binary)
        finally:
            server.terminate()
            server.wait(timeout=5)
