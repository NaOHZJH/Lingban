"""Black-box tests, run with python tests/cli.py <robot_voice executable>."""
from array import array
import math
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import time
import wave

exe = Path(sys.argv[1]).resolve()


def run(*args, data=b"", success=True):
    p = subprocess.run([exe, *args], input=data, capture_output=True, timeout=30)
    assert (p.returncode == 0) == success, (args, p.returncode, p.stderr[:300])
    if not success:
        assert p.stderr
    return p.stderr


def read(path, rate=44100):
    with wave.open(str(path), "rb") as wav:
        assert (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) == (rate, 1, 2)
        samples = array("h", wav.readframes(wav.getnframes()))
        if sys.byteorder == "big":
            samples.byteswap()
        assert len(samples) == wav.getnframes()
        assert path.stat().st_size == 44 + 2 * len(samples)
        assert max(map(abs, samples)) <= 8192
        return samples


def midi(samples, start, end):
    # Positive-going crossings in a vowel window, times in ms.
    lo, hi = round(start * 44.1), round(end * 44.1)
    edges = [i for i in range(lo, hi) if samples[i - 1] < 0 < samples[i]]
    assert len(edges) >= 3
    hz = 44100 * (len(edges) - 1) / (edges[-1] - edges[0])
    return round(69 + 12 * math.log2(hz / 440), 2)


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    text = root / "输入 文本.txt"
    output = root / "机械音.wav"
    run("--selftest")
    text.write_bytes("妈麻马骂".encode("utf-8-sig"))
    assert not run("--text-file", text, "-o", output)
    raw = output.read_bytes()
    run("-o", output, data=text.read_bytes())
    assert raw == output.read_bytes()
    samples = read(output)
    assert len(samples) == 31752
    curves = []
    for i in range(4):
        base = 180 * i + 50
        curves.append([midi(samples, base+a, base+b)
                       for a, b in [(5, 27), (41, 63), (92, 114)]])
    print("MIDI (early / middle / late):", curves)
    flat, rise, dip, fall = curves
    assert max(flat) - min(flat) < .2 and abs(flat[0] - 66) < .2
    assert rise[0] < rise[1] < rise[2]
    assert dip[0] > dip[1] < dip[2] and dip[2] > dip[0]
    assert fall[0] > fall[1] > fall[2]
    for word, strong, weak in [("hello", (190, 280), (65, 95)),
                               ("robot", (70, 180), (270, 287))]:
        assert not run("--text", word, "-o", output)
        samples = read(output)
        assert len(samples) == 14112
        assert midi(samples, *strong) > midi(samples, *weak) + 4
    for data in [b"", b"\r\n \t", "\u3000".encode()]:
        run("-o", output, "--speed", "2", data=data)
        assert read(output) == array("h", [0]) * 4410
    run("-o", output, "--rate", "16000", "--speed", "0.5", data=b"a\r\na")
    audio = read(output, 16000)
    assert len(audio) == 26240 and not any(audio[5120:21120])
    run("-o", output, "--rate", "96000", "--speed", "2", data="吗".encode())
    assert len(read(output, 96000)) == 5184
    assert run("-o", output, data="😀龘7brrr".encode()).count(b"warning") == 4
    assert not run("-o", output, "--rate", "16000", "--speed", "2", data=("你" * 10000).encode())
    assert output.stat().st_size == 44 + 2 * 16000 * 900
    output.write_bytes(b"untouched")
    for bad in [b"\x80", b"\xc0\x80", b"\xe0\x80\x80", b"\xed\xa0\x80",
                b"\xf4\x90\x80\x80", b"\xf0\x90", b"\xc2x", b"a"*10001, b"a"*40005]:
        run("-o", output, data=bad, success=False)
    for args in [("--text", "你好"), ("--text", "x", "--text-file", text),
                 ("--speed", "NaN"), ("--speed", "inf"), ("--speed", "2.01"),
                 ("--rate", "15999"), ("--rate", "44100.1"), ("--selftest",),
                 ("--text-file", root/"missing")]:
        run("-o", output, *args, success=False)
    assert output.read_bytes() == b"untouched"
    run("--text-file", text, "-o", text, success=False)
    assert text.read_bytes() == "妈麻马骂".encode("utf-8-sig")
    run("--text", "x", "-o", root, success=False)
    data = ("你好，Lingban！Hello world. 妈麻马骂。" * 8).encode()
    timings = []
    for _ in range(3):
        begin = time.perf_counter()
        assert not run("-o", output, data=data)
        timings.append(time.perf_counter() - begin)
    seconds = len(read(output)) / 44100
    elapsed = statistics.median(timings)
    print(f"CLI OK: {seconds:.3f}s audio, median {elapsed:.4f}s ({elapsed/seconds:.2%})")
    assert seconds >= 10 and elapsed < seconds * .1
