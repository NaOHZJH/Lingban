"""情绪提取与规则分类。

真实模型以 `[emotion:<值>]` 标记在回复末尾输出情绪，这里负责解析与剥离；
无法解析时用规则函数兜底。情绪来源的差异收敛在本模块与 LLM 适配层，
统一通过 `LLMChunk.emotion` 交付，不改动 WebSocket 与协议层。
"""

import re

from ..protocol.models import Emotion

# 仅匹配文本末尾的情绪标记，允许标记内外有空白
_MARKER = re.compile(r"\[emotion:\s*(neutral|happy|sad|curious)\s*\]\s*$")


def parse_emotion_marker(text: str) -> tuple[str, Emotion | None]:
    """解析并剥离文本末尾的情绪标记。

    返回 (去除标记后的文本, 情绪)；无合法标记时返回 (原文, None)。
    """
    match = _MARKER.search(text)
    if match is None:
        return text, None
    return text[: match.start()].rstrip(), Emotion(match.group(1))


def classify_emotion(text: str) -> Emotion:
    """基于关键词的规则分类，作为模型未输出合法标记时的兜底。"""
    if any(word in text for word in ("开心", "高兴", "喜欢", "太好了")):
        return Emotion.HAPPY
    if any(word in text for word in ("难过", "伤心", "累", "疲惫", "不开心")):
        return Emotion.SAD
    if any(word in text for word in ("为什么", "吗", "？", "?")):
        return Emotion.CURIOUS
    return Emotion.NEUTRAL
