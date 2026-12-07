#!/usr/bin/env bash
set -euo pipefail

# Build the Python AI service as a Tauri sidecar for the current macOS host.
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
TAURI_DIR="$ROOT/tauri"
export PATH="$HOME/.cargo/bin:$PATH"

TRIPLE="$(rustc --print host-tuple)"
PYTHON="$ROOT/.venv/bin/python"

if [[ ! -x "$PYTHON" ]]; then
  echo "缺少项目 .venv：$PYTHON" >&2
  exit 1
fi

cd "$ROOT"
"$PYTHON" -m PyInstaller packaging/ai_service.spec \
  --distpath build/sidecar-dist \
  --workpath build/sidecar-work \
  --clean

mkdir -p "$TAURI_DIR/src-tauri/binaries"
cp build/sidecar-dist/ai_service "$TAURI_DIR/src-tauri/binaries/ai_service-$TRIPLE"
chmod +x "$TAURI_DIR/src-tauri/binaries/ai_service-$TRIPLE"

echo "sidecar: tauri/src-tauri/binaries/ai_service-$TRIPLE"
