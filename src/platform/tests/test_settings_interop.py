"""Run after building settings_tests: Python verifies C++ TOML round trips."""
import subprocess
import sys
import tempfile
import tomllib
from pathlib import Path

binary = Path(sys.argv[1]).resolve()
fixtures = [
    """[model]
base_url = 'https://example.invalid/v1'
model = "\\u4F60\\u597D" # unicode
api_key = 'fake'
timeout_seconds = 12.5
context_window = 16384
max_output_tokens = 2048
[logging]
level = 'DEBUG'
""",
    """model = {base_url = 'http://localhost:11434/v1', model = 'old', api_key_env = 'TEST_KEY', timeout_seconds = 1_200, context_window = 32_768, max_output_tokens = 1024}
logging.level = "INFO"
""",
    """[model]
base_url = "https://example.invalid/v1"
model = """ + "\'\'\'multi\\nline\'\'\'" + """
api_key = "fake"
""",
    """[model]
base_url = "https://example.invalid/v1"
model = "m"
api_key = "fake"
[character]
card = "characters/demo/card.json"
""",
]
for fixture in fixtures:
    with tempfile.TemporaryDirectory(prefix="lingban-interop-") as folder:
        config = Path(folder) / "config.toml"
        config.write_text(fixture, encoding="utf-8")
        expected = tomllib.loads(fixture)
        expected["model"]["model"] = "changed"
        subprocess.run([str(binary), folder], check=True)
        actual = tomllib.loads(config.read_text(encoding="utf-8"))
        assert actual == expected, "TOML values changed unexpectedly"
        before = config.read_bytes()
        subprocess.run([str(binary), folder], check=True)
        assert config.read_bytes() == before, "No-op save changed config"
print("4 TOML interop fixtures passed, including no-op saves")
