"""固定人格资源加载与模型上下文组装。"""

from dataclasses import dataclass
from pathlib import Path

from ..config import ConfigurationError
from ..llm.base import ChatMessage
from .sessions import Session

PERSONA_ID = "lingban"
PERSONA_VERSION = "1"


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


def build_messages(persona: Persona, session: Session, current_text: str) -> list[ChatMessage]:
    messages = [ChatMessage(role="system", content=persona.system_prompt)]
    messages.extend(ChatMessage(role=message.role, content=message.content) for message in session.messages)
    messages.append(ChatMessage(role="user", content=current_text))
    return messages
