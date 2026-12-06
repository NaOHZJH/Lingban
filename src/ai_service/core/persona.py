"""人格资源加载与校验。上下文组装见 core/context.py。"""

import re
from dataclasses import dataclass
from pathlib import Path

from ..config import ConfigurationError

PERSONA_ID = "lingban"
PERSONA_VERSION = "1"

MAX_PERSONA_ID_CHARS = 64
MAX_PERSONA_VERSION_CHARS = 64
MAX_PERSONA_PROMPT_BYTES = 256 * 1024

_PERSONA_ID_PATTERN = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]{0,63}")
_PERSONA_VERSION_PATTERN = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]{0,63}")


class PersonaValidationError(ValueError):
    """自定义人格字段无效；错误消息不包含人格正文。"""


@dataclass(frozen=True, slots=True)
class Persona:
    """固定人格：标识、版本与作为 system 提示的正文。"""

    persona_id: str
    version: str
    system_prompt: str


def load_persona(resources_dir: Path) -> Persona:
    path = resources_dir / "persona" / "default.md"
    try:
        prompt = path.read_text(encoding="utf-8").strip()
    except OSError:
        raise ConfigurationError(f"无法读取人格资源：{path}") from None
    if not prompt:
        raise ConfigurationError(f"人格资源为空：{path}")
    return Persona(PERSONA_ID, PERSONA_VERSION, prompt)


def make_persona(persona_id: str, version: str, system_prompt: str) -> Persona:
    """校验并构造自定义人格；错误消息只描述字段，不回显人格正文。"""
    if not isinstance(persona_id, str) or not isinstance(version, str) or not isinstance(system_prompt, str):
        raise PersonaValidationError("人格 id、version、system_prompt 必须均为字符串")
    if len(persona_id) > MAX_PERSONA_ID_CHARS or _PERSONA_ID_PATTERN.fullmatch(persona_id) is None:
        raise PersonaValidationError(
            "persona_id 必须为 1-64 位 ASCII 字母、数字、点、下划线或连字符，且以字母或数字开头"
        )
    if len(version) > MAX_PERSONA_VERSION_CHARS or _PERSONA_VERSION_PATTERN.fullmatch(version) is None:
        raise PersonaValidationError(
            "persona_version 必须为 1-64 位 ASCII 字母、数字、点、下划线或连字符，且以字母或数字开头"
        )

    prompt = system_prompt.strip()
    if not prompt:
        raise PersonaValidationError("system_prompt 不能为空")
    if "\x00" in prompt:
        raise PersonaValidationError("system_prompt 不能包含 NUL 字符")
    try:
        encoded = prompt.encode("utf-8")
    except UnicodeEncodeError:
        raise PersonaValidationError("system_prompt 不是有效 UTF-8") from None
    if len(encoded) > MAX_PERSONA_PROMPT_BYTES:
        raise PersonaValidationError("system_prompt 不能超过 256 KiB")
    return Persona(persona_id, version, prompt)
