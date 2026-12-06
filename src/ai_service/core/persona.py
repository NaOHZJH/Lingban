"""人格加载：内置资源或配置指定的角色卡。上下文组装见 core/context.py。"""

from dataclasses import dataclass
from pathlib import Path

from ..config import ConfigurationError
from .character import load_character_card

PERSONA_ID = "lingban"
PERSONA_VERSION = "1"
PERSONA_NAME = "灵伴"


@dataclass(frozen=True, slots=True)
class Persona:
    """当前角色：标识、版本、显示名与作为 system 提示的正文。"""

    persona_id: str
    version: str
    name: str
    system_prompt: str


def load_persona(resources_dir: Path, card_path: Path | None = None) -> Persona:
    if card_path is not None:
        card = load_character_card(card_path)
        return Persona(card.id, card.version, card.name, card.system_prompt)

    path = resources_dir / "persona" / "default.md"
    try:
        prompt = path.read_text(encoding="utf-8").strip()
    except OSError:
        raise ConfigurationError(f"无法读取人格资源：{path}") from None
    if not prompt:
        raise ConfigurationError(f"人格资源为空：{path}")
    return Persona(PERSONA_ID, PERSONA_VERSION, PERSONA_NAME, prompt)
