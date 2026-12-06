"""会话存储、历史裁剪、过期与人格上下文测试。"""

import tempfile
import unittest
from datetime import datetime, timedelta, timezone
from pathlib import Path

from ai_service.config import ConfigurationError
from ai_service.core.persona import (
    MAX_PERSONA_PROMPT_BYTES,
    PersonaValidationError,
    load_persona,
    make_persona,
)
from ai_service.core.sessions import SessionCapacityError, SessionStore


class Clock:
    def __init__(self) -> None:
        self.now = datetime(2026, 11, 29, tzinfo=timezone.utc)

    def __call__(self) -> datetime:
        return self.now

    def advance(self, seconds: int) -> None:
        self.now += timedelta(seconds=seconds)


def make_store(clock: Clock, **kwargs) -> SessionStore:
    return SessionStore(persona_id="persona", persona_version="1", clock=clock, **kwargs)


class SessionStoreTest(unittest.TestCase):
    def setUp(self) -> None:
        self.clock = Clock()

    def test_create_and_accept(self) -> None:
        store = make_store(self.clock)
        session = store.create("sess_1")
        self.assertEqual(store.get("sess_1"), session)
        self.assertEqual(session.persona_id, "persona")
        self.assertEqual(session.persona_version, "1")
        self.assertIsNone(session.active_request_id)

        store.accept_request(session, "req_1")
        self.assertIn("req_1", session.used_request_ids)
        self.assertEqual(session.active_request_id, "req_1")
        with self.assertRaises(ValueError):
            store.accept_request(session, "req_1")
        with self.assertRaises(ValueError):
            store.accept_request(session, "req_2")

    def test_commit_turn(self) -> None:
        store = make_store(self.clock)
        session = store.create("sess_1")
        store.accept_request(session, "req_1")
        store.commit_turn(session, "req_1", "你好", "你好呀", "happy")

        self.assertIsNone(session.active_request_id)
        self.assertIn("req_1", session.used_request_ids)
        self.assertEqual([message.role for message in session.messages], ["user", "assistant"])
        self.assertEqual(session.messages[0].content, "你好")
        self.assertIsNone(session.messages[0].emotion)
        self.assertEqual(session.messages[1].content, "你好呀")
        self.assertEqual(session.messages[1].emotion, "happy")
        with self.assertRaises(ValueError):
            store.commit_turn(session, "req_1", "重复", "重复", "neutral")

    def test_history_trim_by_turns(self) -> None:
        store = make_store(self.clock, max_history_turns=2, max_history_chars=100_000)
        session = store.create("sess_1")
        for index in range(1, 4):
            request_id = f"req_{index}"
            store.accept_request(session, request_id)
            store.commit_turn(session, request_id, f"u{index}", f"a{index}", "neutral")

        self.assertEqual(len(session.messages), 4)
        self.assertEqual([message.content for message in session.messages], ["u2", "a2", "u3", "a3"])

    def test_history_trim_keeps_latest_turn(self) -> None:
        store = make_store(self.clock, max_history_turns=50, max_history_chars=12)
        session = store.create("sess_1")
        store.accept_request(session, "req_1")
        store.commit_turn(session, "req_1", "a" * 5, "b" * 5, "neutral")
        store.accept_request(session, "req_2")
        store.commit_turn(session, "req_2", "c" * 6, "d" * 6, "neutral")

        self.assertEqual(len(session.messages), 2)
        self.assertEqual(session.messages[0].content, "c" * 6)

    def test_idle_expiry(self) -> None:
        store = make_store(self.clock, idle_seconds=60)
        session = store.create("sess_1")
        self.clock.advance(61)
        self.assertIsNone(store.get("sess_1"))
        self.assertEqual(len(store), 0)

        active = store.create("sess_2")
        store.accept_request(active, "req_1")
        self.clock.advance(61)
        self.assertIs(store.get("sess_2"), active)

    def test_capacity_evicts_idle(self) -> None:
        store = make_store(self.clock, max_sessions=2)
        store.create("sess_1")
        self.clock.advance(1)
        store.create("sess_2")
        self.clock.advance(1)
        store.create("sess_3")

        self.assertIsNone(store.get("sess_1"))
        self.assertIsNotNone(store.get("sess_2"))
        self.assertIsNotNone(store.get("sess_3"))

    def test_capacity_fails_when_all_active(self) -> None:
        store = make_store(self.clock, max_sessions=1)
        session = store.create("sess_1")
        store.accept_request(session, "req_1")
        with self.assertRaises(SessionCapacityError):
            store.create("sess_2")

    def test_clear_active(self) -> None:
        store = make_store(self.clock)
        session = store.create("sess_1")
        store.accept_request(session, "req_1")
        store.clear_active(session, "req_1")
        self.assertIsNone(session.active_request_id)
        self.assertIn("req_1", session.used_request_ids)

    def test_set_persona_clears_sessions_and_updates_new_sessions(self) -> None:
        store = make_store(self.clock)
        store.create("sess_1")
        store.create("sess_2")

        cleared = store.set_persona("custom-persona", "2.0")

        self.assertEqual(cleared, 2)
        self.assertEqual(len(store), 0)
        session = store.create("sess_3")
        self.assertEqual(session.persona_id, "custom-persona")
        self.assertEqual(session.persona_version, "2.0")


class PersonaTest(unittest.TestCase):
    def test_load_persona(self) -> None:
        resources = Path(__file__).resolve().parents[1] / "src" / "ai_service" / "resources"
        persona = load_persona(resources)
        self.assertEqual(persona.persona_id, "lingban")
        self.assertEqual(persona.version, "1")
        self.assertIn("灵伴", persona.system_prompt)

    def test_missing_persona(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            with self.assertRaises(ConfigurationError):
                load_persona(Path(temporary))

    def test_make_persona_valid_strips_prompt(self) -> None:
        persona = make_persona("my.persona_1", "v2-rc.1", "  新的人格正文 \n")
        self.assertEqual(persona.persona_id, "my.persona_1")
        self.assertEqual(persona.version, "v2-rc.1")
        self.assertEqual(persona.system_prompt, "新的人格正文")

    def test_make_persona_rejects_invalid_fields(self) -> None:
        secret = "机密人格正文"
        cases = [
            (123, "1", secret),
            ("persona", 1, secret),
            ("persona", "1", 123),
            ("", "1", secret),
            ("_leading", "1", secret),
            ("bad id", "1", secret),
            ("a" * 65, "1", secret),
            ("persona", "", secret),
            ("persona", "-bad", secret),
            ("persona", "v" * 65, secret),
            ("persona", "1", "   "),
            ("persona", "1", secret + "\x00"),
            ("persona", "1", "\ud800"),
            ("persona", "1", "a" * (MAX_PERSONA_PROMPT_BYTES + 1)),
        ]
        for persona_id, version, prompt in cases:
            with self.subTest(persona_id=persona_id, version=version):
                with self.assertRaises(PersonaValidationError) as caught:
                    make_persona(persona_id, version, prompt)
                self.assertNotIn(secret, str(caught.exception))


if __name__ == "__main__":
    unittest.main()
