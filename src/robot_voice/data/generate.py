"""Regenerate pinyin.inc from the official Unicode 17.0.0 Unihan.zip."""
import hashlib
from pathlib import Path
import sys
import unicodedata
import zipfile

archive = Path(sys.argv[1])
digest = "f7a48b2b545acfaa77b2d607ae28747404ce02baefee16396c5d2d7a8ef34b5e"
if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
    raise SystemExit("Expected Unicode 17.0.0 Unihan.zip")

# GB 2312 level one. Decode only assigned positions in the final row.
common = {bytes((row, col)).decode("gb2312") for row in range(0xb0, 0xd8)
          for col in range(0xa1, 0xfa if row == 0xd7 else 0xff)}
assert len(common) == 3755


def normalize(reading):
    tone = 5
    letters = ""
    for c in unicodedata.normalize("NFD", reading.lower()):
        if c in "\u0304\u0301\u030c\u0300":
            tone = 1 + "\u0304\u0301\u030c\u0300".index(c)
        elif c == "\u0308" and letters.endswith("u"):
            letters = letters[:-1] + "v"
        elif "a" <= c <= "z":
            letters += c
        else:
            raise ValueError(reading)
    return letters + str(tone)


data = {}
with zipfile.ZipFile(archive) as source:
    for line in source.read("Unihan_Readings.txt").decode().splitlines():
        if "\tkMandarin\t" not in line:
            continue
        key, _, raw = line.split("\t")
        char = chr(int(key[2:], 16))
        if char in common:
            assert char not in data
            data[char] = normalize(raw.split()[0])

# Prefer neutral particles in conversational Mandarin.
data.update({"吗": "ma5", "呢": "ne5", "了": "le5", "的": "de5", "吧": "ba5",
             "们": "men5", "着": "zhe5", "么": "me5"})
assert common == data.keys(), common - data.keys()
with Path(__file__).with_name("pinyin.inc").open("w", encoding="utf-8", newline="\n") as out:
    out.write("// Unicode 17.0.0 kMandarin, see UNICODE-LICENSE.txt and generate.py\n")
    for char, reading in sorted(data.items()):
        out.write(f'{{U\'{char}\', "{reading}"}},\n')
