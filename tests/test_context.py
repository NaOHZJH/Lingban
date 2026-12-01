"""上下文组装与 token 预算测试。"""

import unittest
from datetime import datetime, timezone

from ai_service.config import ServiceConfig
from ai_service.core.context import (
    MESSAGE_OVERHEAD,
    ContextBudget,
    InputTooLarge,
    assemble_context,
    estimate_messages_tokens,
    estimate_tokens,
    minimal_input_tokens,
)
from ai_service.core.sessions import Message
from ai_service.llm.base import ChatMessage


def make_message(role: str, content: str) -> Message:
    return Message(
        message_id="m",
        request_id="r",
        role=role,
        content=content,
        created_at=datetime(2026, 12, 1, tzinfo=timezone.utc),
    )


def make_turn(index: int) -> list[Message]:
    """一轮历史：40 个 ASCII 字符 = 10 token + 4 开销 = 每条 14，成对 28。"""
    return [
        make_message("user", f"{index:02d}" + "x" * 38),
        make_message("assistant", f"{index:02d}" + "y" * 38),
    ]


class EstimateTokensTest(unittest.TestCase):
    def test_empty(self) -> None:
        self.assertEqual(estimate_tokens(""), 0)

    def test_ascii(self) -> None:
        self.assertEqual(estimate_tokens("hello"), 2)  # 5*0.25=1.25 → 2

    def test_cjk(self) -> None:
        self.assertEqual(estimate_tokens("你好"), 3)  # 2*1.5

    def test_mixed(self) -> None:
        self.assertEqual(estimate_tokens("你好abc"), 4)  # 3 + 0.75 → 4

    def test_cjk_punctuation(self) -> None:
        self.assertEqual(estimate_tokens("。"), 2)  # U+3002 属 CJK 区间

    def test_emoji_stack(self) -> None:
        # U+1F600 不在 CJK 区间，按其余字符计 0.25
        self.assertEqual(estimate_tokens("😀"), 1)


class BudgetTest(unittest.TestCase):
    def test_from_config(self) -> None:
        config = ServiceConfig(
            base_url="https://example.invalid/v1",
            model="m",
            api_key="k",
            context_window=4096,
            max_output_tokens=1024,
        )
        self.assertEqual(ContextBudget.from_config(config).prompt_tokens, 4096 - 1024 - 512)

    def test_minimal_input_tokens(self) -> None:
        self.assertEqual(minimal_input_tokens("你好", "hi"), 3 + 1 + 2 * MESSAGE_OVERHEAD)

    def test_estimate_messages_tokens(self) -> None:
        messages = [ChatMessage("system", "P"), ChatMessage("user", "C")]
        self.assertEqual(estimate_messages_tokens(messages), 2 * (1 + MESSAGE_OVERHEAD))


class AssembleContextTest(unittest.TestCase):
    def setUp(self) -> None:
        # 人格与当前输入各 1 token → 每条消息 5 token，共 10
        self.persona = "P"
        self.current = "C"

    def test_no_history(self) -> None:
        messages = assemble_context(self.persona, [], self.current, ContextBudget(10))
        self.assertEqual([m.role for m in messages], ["system", "user"])
        self.assertEqual(messages[0].content, self.persona)
        self.assertEqual(messages[-1].content, self.current)

    def test_history_fits(self) -> None:
        history = make_turn(1) + make_turn(2)
        messages = assemble_context(self.persona, history, self.current, ContextBudget(66))
        self.assertEqual([m.role for m in messages], ["system", "user", "assistant", "user", "assistant", "user"])
        self.assertEqual([m.content for m in messages[1:5]], [m.content for m in history])

    def test_drops_oldest_turn_when_over_budget(self) -> None:
        history = make_turn(1) + make_turn(2)
        messages = assemble_context(self.persona, history, self.current, ContextBudget(65))
        self.assertEqual([m.role for m in messages], ["system", "user", "assistant", "user"])
        # 保留的是最新一轮
        self.assertEqual(messages[1].content, history[2].content)
        self.assertEqual(messages[2].content, history[3].content)

    def test_keeps_pairs_whole(self) -> None:
        history = make_turn(1) + make_turn(2) + make_turn(3)
        messages = assemble_context(self.persona, history, self.current, ContextBudget(10 + 28))
        self.assertEqual([m.role for m in messages], ["system", "user", "assistant", "user"])
        self.assertEqual(messages[1].content, history[4].content)

    def test_current_always_last(self) -> None:
        history = make_turn(1) + make_turn(2)
        messages = assemble_context(self.persona, history, self.current, ContextBudget(10))
        self.assertEqual(messages[-1].content, self.current)
        self.assertEqual(len(messages), 2)

    def test_odd_history_kept_as_single_message(self) -> None:
        history = [make_message("user", "x" * 40)]  # 单条 14 token
        messages = assemble_context(self.persona, history, self.current, ContextBudget(10 + 14))
        self.assertEqual([m.role for m in messages], ["system", "user", "user"])
        self.assertEqual(messages[1].content, history[0].content)

    def test_raises_when_input_too_large(self) -> None:
        with self.assertRaises(InputTooLarge):
            assemble_context(self.persona, [], self.current, ContextBudget(9))

    def test_exact_budget_boundary(self) -> None:
        messages = assemble_context(self.persona, make_turn(1), self.current, ContextBudget(10 + 28))
        self.assertEqual(len(messages), 4)


if __name__ == "__main__":
    unittest.main()
