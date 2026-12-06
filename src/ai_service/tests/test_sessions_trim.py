"""历史裁剪硬上限回归测试：单轮超长也必须删除。"""

import unittest
from datetime import datetime, timezone

from ai_service.core.sessions import SessionStore


class FixedClock:
    def __call__(self) -> datetime:
        return datetime(2026, 11, 30, tzinfo=timezone.utc)


class HistoryHardLimitTest(unittest.TestCase):
    def test_single_turn_over_char_limit_is_dropped(self) -> None:
        store = SessionStore(
            persona_id="persona",
            persona_version="1",
            max_history_chars=10,
            clock=FixedClock(),
        )
        session = store.create("sess_1")
        store.accept_request(session, "req_1")
        store.commit_turn(session, "req_1", "u" * 6, "a" * 6, "neutral")

        self.assertEqual(session.messages, [])
        self.assertLessEqual(sum(len(message.content) for message in session.messages), 10)
        self.assertIsNone(session.active_request_id)


if __name__ == "__main__":
    unittest.main()
