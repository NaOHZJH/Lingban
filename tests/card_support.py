"""测试用角色卡文件生成。"""

import json
from pathlib import Path

DEFAULT_CARD = {
    "schema_version": 1,
    "id": "demo",
    "version": "1",
    "name": "测试角色",
    "prompt_file": "persona.md",
    "appearance": "appearance",
    "emotion_actions": {"happy": "happy"},
}


def write_character_card(
    directory: Path,
    *,
    card: dict | None = None,
    replace: bool = False,
    prompt: str = "你是测试角色。",
    png: bool = True,
) -> Path:
    """在 directory 下生成一份可用的角色卡，返回 card.json 路径。"""
    directory = Path(directory)
    appearance = directory / "appearance"
    (appearance / "idle").mkdir(parents=True, exist_ok=True)
    if png:
        (appearance / "idle" / "frame_00.png").write_bytes(b"png")
    (directory / "persona.md").write_text(prompt, encoding="utf-8")

    if card is None:
        data = dict(DEFAULT_CARD)
    elif replace:
        data = dict(card)
    else:
        data = {**DEFAULT_CARD, **card}
    data = {key: value for key, value in data.items() if value is not None}
    path = directory / "card.json"
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")
    return path
