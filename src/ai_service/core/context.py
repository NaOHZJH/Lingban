"""模型上下文组装与 token 预算控制。

按保守启发式估算 token，把「人格 + 最近历史 + 当前输入」组装为一次请求的
模型消息；历史按整轮从新到旧保留，放不下即停止。组装期裁剪不影响会话
存储；后续的启发式压缩与滚动摘要可在本模块扩展。
"""

import math
from dataclasses import dataclass
from typing import TYPE_CHECKING

from ..config import ServiceConfig
from ..llm.base import ChatMessage

if TYPE_CHECKING:
    from .sessions import Message

# 保守估算权重：CJK 字符按 1.5 token/字，其余按 0.25 token/字，向上取整
_CJK_WEIGHT = 1.5
_OTHER_WEIGHT = 0.25
MESSAGE_OVERHEAD = 4  # 每条消息的角色与模板开销
SAFETY_RESERVE = 512  # 预留给 chat 模板与估算误差

# 常见 CJK 与全角字符区间
_CJK_RANGES = (
    (0x2E80, 0x2EFF),  # CJK 部首补充
    (0x3000, 0x303F),  # CJK 标点
    (0x3040, 0x30FF),  # 日文假名
    (0x3400, 0x4DBF),  # CJK 扩展 A
    (0x4E00, 0x9FFF),  # CJK 基本区
    (0xAC00, 0xD7AF),  # 韩文音节
    (0xF900, 0xFAFF),  # CJK 兼容
    (0xFF00, 0xFFEF),  # 全角形式
)


class InputTooLarge(ValueError):
    """人格加当前输入已超出上下文预算。"""


def _is_cjk(char: str) -> bool:
    code = ord(char)
    return any(start <= code <= end for start, end in _CJK_RANGES)


def estimate_tokens(text: str) -> int:
    """保守估算文本的 token 数（CJK 1.5、其余 0.25，向上取整）。"""
    total = 0.0
    for char in text:
        total += _CJK_WEIGHT if _is_cjk(char) else _OTHER_WEIGHT
    return math.ceil(total)


@dataclass(frozen=True, slots=True)
class ContextBudget:
    """单次请求可用的输入预算，已扣除输出预留与安全余量。"""

    prompt_tokens: int

    @classmethod
    def from_config(cls, config: ServiceConfig) -> "ContextBudget":
        return cls(config.context_window - config.max_output_tokens - SAFETY_RESERVE)

    def fits(self, tokens: int) -> bool:
        return tokens <= self.prompt_tokens


def message_tokens(message: ChatMessage) -> int:
    return estimate_tokens(message.content) + MESSAGE_OVERHEAD


def estimate_messages_tokens(messages: list[ChatMessage]) -> int:
    return sum(message_tokens(message) for message in messages)


def minimal_input_tokens(persona_prompt: str, current_text: str) -> int:
    """人格 + 当前输入的最小开销，用于请求创建前的预算检查。"""
    return estimate_tokens(persona_prompt) + estimate_tokens(current_text) + 2 * MESSAGE_OVERHEAD


def _turns_newest_first(history: list["Message"]) -> list[list["Message"]]:
    """把成对存储的历史按整轮从新到旧分组；奇数长度时最早的单条自成一组。"""
    turns: list[list["Message"]] = []
    end = len(history)
    while end > 0:
        start = max(end - 2, 0)
        turns.append(history[start:end])
        end = start
    return turns


def assemble_context(
    persona_prompt: str,
    history: list["Message"],
    current_text: str,
    budget: ContextBudget,
) -> list[ChatMessage]:
    """按预算组装模型消息：人格 + 最近整轮历史 + 当前输入。

    当前输入永远保留；人格与当前输入本身超预算时抛出 InputTooLarge，
    正常应由请求创建前的前置检查拦截。
    """
    system = ChatMessage(role="system", content=persona_prompt)
    current = ChatMessage(role="user", content=current_text)
    remaining = budget.prompt_tokens - message_tokens(system) - message_tokens(current)
    if remaining < 0:
        raise InputTooLarge

    kept: list[ChatMessage] = []
    for turn in _turns_newest_first(history):
        turn_messages = [ChatMessage(role=message.role, content=message.content) for message in turn]
        cost = sum(message_tokens(message) for message in turn_messages)
        if cost > remaining:
            break
        remaining -= cost
        kept[:0] = turn_messages
    return [system, *kept, current]
