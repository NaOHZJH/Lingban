"""Build a self-contained, offline blind listening test from both synthesis paths."""
import base64
import json
from pathlib import Path
import subprocess
import sys

if len(sys.argv) != 4:
    raise SystemExit("listen.py <voice_m0> <robot_voice> <output-directory>")
manual, cli, root = (Path(a).resolve() for a in sys.argv[1:])
root.mkdir(parents=True, exist_ok=True)
subprocess.run([manual, root], check=True)

tones = {f"tone{i}": c for i, c in enumerate("妈麻马骂", 1)}
stress = {"hello": 2, "robot": 1, "information": 3, "beautiful": 1, "computer": 2,
          "today": 2, "language": 1, "together": 2, "about": 2, "people": 1}
phrases = dict(zip(["zh1", "zh2", "zh3", "zh4", "zh5", "en1", "en2", "en3", "en4", "en5"],
                   ["你好世界", "一二四八", "今天下雨", "你好吗", "大家好",
                    "Hello world.", "we have you", "one two three", "we have robots", "robot language"]))
extras = {"tones": "妈麻马骂", "repeat": "妈妈妈妈", "light": "妈吗", "heads": "妈八他发",
          "mixed": "你好，Lingban！"}
cases = {**tones, **dict(zip(stress, stress)), **phrases, **extras}
questions = ([["四声", k, i] for i, k in enumerate(tones, 1)] * 5
             + [["重音", k, v] for k, v in stress.items()]
             + [["语种", k, 1 if k.startswith("zh") else 2] for k in phrases])
(root / "M6").mkdir(exist_ok=True)
for key, text in cases.items():
    path = root / "M6" / (key + ".wav")
    result = subprocess.run([cli, "-o", path], input=text.encode(), stderr=subprocess.PIPE, check=True)
    if result.stderr:
        raise ValueError(result.stderr)
    if (root / "B" / path.name).read_bytes() != path.read_bytes():
        raise ValueError(f"{key}: manual B / text synthesis mismatch")
audio = {}
for group in ["A", "B", "C", "M6"]:
    audio[group] = {}
    for key in [*cases, *([] if group == "M6" else ["lowhigh", "highlow"])]:
        path = root / group / (key + ".wav")
        audio[group][key] = base64.b64encode(path.read_bytes()).decode("ascii")

model = dict(audio=audio, questions=questions, cases=cases, extras=extras)
template = Path(__file__).with_name("listen.html").read_text(encoding="utf-8")
(root / "index.html").write_text(template.replace("/*DATA*/null", json.dumps(model)), encoding="utf-8")
print("Listening test:", root / "index.html")
