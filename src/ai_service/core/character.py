"""角色卡加载与校验。

角色卡是 AI 服务、platform、pet 共用的 JSON 契约；字段与校验规则见
docs/character-card.md。这里只依赖标准库，platform/pet 的 C++ 实现遵循同一份规则。
"""

import json
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from ..config import ConfigurationError

MAX_CARD_BYTES = 256 * 1024
MAX_PROMPT_BYTES = 256 * 1024
MAX_VERSION_LENGTH = 64
MAX_NAME_LENGTH = 64

EMOTIONS = ("neutral", "happy", "sad", "curious")
DEFAULT_EMOTION_ACTIONS = {
    "neutral": "idle",
    "happy": "happy",
    "sad": "sad",
    "curious": "curious",
}

_ID_PATTERN = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]{0,63}\Z")
_ACTION_PATTERN = re.compile(r"[A-Za-z0-9._-]{1,64}\Z")
_RESERVED_NAMES = {"CON", "PRN", "AUX", "NUL"} | {
    f"{prefix}{index}" for prefix in ("COM", "LPT") for index in range(1, 10)
}


@dataclass(frozen=True, slots=True)
class CharacterCard:
    """一张已经通过校验的角色卡。"""

    schema_version: int
    id: str
    version: str
    name: str
    system_prompt: str
    appearance: Path
    emotion_actions: dict[str, str]
    path: Path


def _fail(path: Path, message: str):
    raise ConfigurationError(f"角色卡 {path}：{message}") from None


def _read_text(path: Path, limit: int, label: str) -> str:
    try:
        with path.open("rb") as stream:
            data = stream.read(limit + 1)
    except OSError:
        _fail(path, f"无法读取{label}")
    if len(data) > limit:
        _fail(path, f"{label}超过 {limit} 字节上限")
    try:
        return data.decode("utf-8-sig")
    except UnicodeDecodeError:
        _fail(path, f"{label}不是有效的 UTF-8")


def _unique_object(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate key")
        result[key] = value
    return result


def _encode_ok(text: str, field: str, path: Path) -> None:
    try:
        text.encode("utf-8")
    except UnicodeEncodeError:
        _fail(path, f"{field} 不是有效的 UTF-8")


def _required_text(data: dict[str, Any], key: str, path: Path, limit: int) -> str:
    value = data.get(key)
    if not isinstance(value, str) or not value.strip():
        _fail(path, f"{key} 必须为非空字符串")
    if any(ord(char) < 32 or ord(char) == 127 for char in value):
        _fail(path, f"{key} 不能包含控制字符")
    if len(value) > limit:
        _fail(path, f"{key} 超过 {limit} 个字符")
    _encode_ok(value, key, path)
    return value.strip()


def _resolve_inside(base: Path, value: str, field: str, card_path: Path) -> Path:
    """把卡内相对路径解析到卡目录内，拒绝绝对路径与越界（含符号链接）。"""
    _encode_ok(value, field, card_path)
    candidate = Path(value)
    if candidate.is_absolute() or candidate.drive or candidate.root:
        _fail(card_path, f"{field} 必须为相对路径")
    try:
        base_resolved = base.resolve()
        resolved = (base_resolved / candidate).resolve()
    except (OSError, RuntimeError, ValueError):
        _fail(card_path, f"{field} 路径无效")
    if not resolved.is_relative_to(base_resolved):
        _fail(card_path, f"{field} 不能指向角色卡目录之外")
    return resolved


def _has_png_action(directory: Path) -> bool:
    try:
        actions = list(directory.iterdir())
    except OSError:
        return False
    for action in actions:
        if action.is_dir() is False:
            continue
        try:
            for file in action.iterdir():
                if file.is_file() and file.suffix.lower() == ".png":
                    return True
        except OSError:
            continue
    return False


def load_character_card(path: Path | str) -> CharacterCard:
    """读取并校验角色卡；任何问题都以 ConfigurationError 抛出。"""
    card_path = Path(path)
    try:
        resolved = card_path.resolve()
    except (OSError, RuntimeError, ValueError):
        _fail(card_path, "路径无效")
    if not resolved.is_file():
        _fail(card_path, "文件不存在")

    text = _read_text(resolved, MAX_CARD_BYTES, "角色卡")
    try:
        data = json.loads(text, object_pairs_hook=_unique_object)
    except (json.JSONDecodeError, RecursionError, ValueError):
        _fail(resolved, "不是有效的 JSON")
    if not isinstance(data, dict):
        _fail(resolved, "顶层必须为对象")

    allowed = {
        "schema_version",
        "id",
        "version",
        "name",
        "system_prompt",
        "prompt_file",
        "appearance",
        "emotion_actions",
    }
    unknown = set(data) - allowed
    if unknown:
        _fail(resolved, "存在未知字段：" + "、".join(sorted(unknown)))

    schema_version = data.get("schema_version")
    if type(schema_version) is not int or schema_version != 1:
        _fail(resolved, "schema_version 必须为整数 1")

    card_id = data.get("id")
    if not isinstance(card_id, str) or _ID_PATTERN.fullmatch(card_id) is None:
        _fail(resolved, "id 必须匹配 [A-Za-z0-9][A-Za-z0-9._-]{0,63}")
    if card_id.upper() in _RESERVED_NAMES:
        _fail(resolved, f"id 不能使用 Windows 保留名：{card_id}")

    version = _required_text(data, "version", resolved, MAX_VERSION_LENGTH)
    name = _required_text(data, "name", resolved, MAX_NAME_LENGTH)

    has_inline = "system_prompt" in data
    has_file = "prompt_file" in data
    if has_inline == has_file:
        _fail(resolved, "system_prompt 与 prompt_file 必须且只能提供一个")
    if has_inline:
        prompt = data["system_prompt"]
        if not isinstance(prompt, str):
            _fail(resolved, "system_prompt 必须为字符串")
        if "\x00" in prompt:
            _fail(resolved, "system_prompt 不能包含 NUL")
        prompt = prompt.strip()
        if not prompt:
            _fail(resolved, "system_prompt 不能为空")
    else:
        prompt_file = data["prompt_file"]
        if not isinstance(prompt_file, str) or not prompt_file.strip():
            _fail(resolved, "prompt_file 必须为非空相对路径")
        prompt_path = _resolve_inside(resolved.parent, prompt_file, "prompt_file", resolved)
        if not prompt_path.is_file():
            _fail(resolved, f"prompt_file 不存在：{prompt_file}")
        prompt = _read_text(prompt_path, MAX_PROMPT_BYTES, "提示词").strip()
        if not prompt:
            _fail(resolved, "提示词不能为空")
        if "\x00" in prompt:
            _fail(resolved, "提示词不能包含 NUL")
    _encode_ok(prompt, "提示词", resolved)

    appearance_value = data.get("appearance")
    if not isinstance(appearance_value, str) or not appearance_value.strip():
        _fail(resolved, "appearance 必须为非空相对路径")
    appearance = _resolve_inside(resolved.parent, appearance_value, "appearance", resolved)
    if not appearance.is_dir():
        _fail(resolved, f"appearance 目录不存在：{appearance_value}")
    if not _has_png_action(appearance):
        _fail(resolved, "appearance 目录中没有动作子目录或 PNG 帧")

    emotion_actions = dict(DEFAULT_EMOTION_ACTIONS)
    raw_emotions = data.get("emotion_actions")
    if raw_emotions is not None:
        if not isinstance(raw_emotions, dict):
            _fail(resolved, "emotion_actions 必须为对象")
        unknown = set(raw_emotions) - set(EMOTIONS)
        if unknown:
            _fail(resolved, "emotion_actions 存在未知情绪：" + "、".join(sorted(unknown)))
        for emotion, action in raw_emotions.items():
            if (
                not isinstance(action, str)
                or _ACTION_PATTERN.fullmatch(action) is None
                or action in {".", ".."}
            ):
                _fail(
                    resolved,
                    f"emotion_actions.{emotion} 必须为单段动作名（[A-Za-z0-9._-]，不含路径分隔符）",
                )
            emotion_actions[emotion] = action

    return CharacterCard(
        schema_version=schema_version,
        id=card_id,
        version=version,
        name=name,
        system_prompt=prompt,
        appearance=appearance,
        emotion_actions=emotion_actions,
        path=resolved,
    )
