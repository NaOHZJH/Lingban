"""角色卡解析与校验测试。"""

import json
import tempfile
import unittest
from pathlib import Path

from ai_service.config import ConfigurationError
from ai_service.core.character import (
    DEFAULT_EMOTION_ACTIONS,
    MAX_CARD_BYTES,
    MAX_PROMPT_BYTES,
    load_character_card,
)
from card_support import DEFAULT_CARD, write_character_card


class CharacterCardTest(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.directory = self.root / "characters" / "demo"

    def write(self, *, card=None, replace=False, prompt="你是测试角色。", png=True):
        return write_character_card(
            self.directory, card=card, replace=replace, prompt=prompt, png=png
        )

    def raw(self, data: dict) -> Path:
        self.write(replace=True, card=dict(data))
        return self.directory / "card.json"

    def assert_rejected(self, path: Path) -> None:
        with self.assertRaises(ConfigurationError):
            load_character_card(path)

    def test_prompt_file_card(self) -> None:
        path = self.write()
        card = load_character_card(path)
        self.assertEqual(card.id, "demo")
        self.assertEqual(card.version, "1")
        self.assertEqual(card.name, "测试角色")
        self.assertEqual(card.system_prompt, "你是测试角色。")
        self.assertEqual(card.appearance, (self.directory / "appearance").resolve())
        expected = dict(DEFAULT_EMOTION_ACTIONS)
        expected["happy"] = "happy"
        self.assertEqual(card.emotion_actions, expected)

    def test_inline_prompt_and_bom(self) -> None:
        path = self.write(
            replace=True,
            card={**DEFAULT_CARD, "system_prompt": "内联人格", "prompt_file": None},
        )
        path.write_bytes(b"\xef\xbb\xbf" + path.read_bytes())
        card = load_character_card(path)
        self.assertEqual(card.system_prompt, "内联人格")

    def test_default_emotion_mapping(self) -> None:
        path = self.write(replace=True, card={k: v for k, v in DEFAULT_CARD.items() if k != "emotion_actions"})
        card = load_character_card(path)
        self.assertEqual(card.emotion_actions, DEFAULT_EMOTION_ACTIONS)

    def test_schema_version_type_traps(self) -> None:
        for value in (True, 1.0, "1", 2, None):
            with self.subTest(value=value):
                self.assert_rejected(self.write(card={"schema_version": value}))

    def test_missing_or_invalid_identity(self) -> None:
        cases = [
            {"id": ""},
            {"id": "bad id"},
            {"id": ".hidden"},
            {"id": "a" * 65},
            {"id": "CON"},
            {"id": "nul"},
            {"version": ""},
            {"version": "a\nb"},
            {"version": "v" * 65},
            {"name": ""},
            {"name": "a\tb"},
            {"name": "名" * 65},
        ]
        for card in cases:
            with self.subTest(card=card):
                self.assert_rejected(self.write(card=card))

    def test_unknown_top_level_field(self) -> None:
        self.assert_rejected(self.write(card={"emtion_actions": {}}))

    def test_prompt_field_combinations(self) -> None:
        both = self.write(replace=True, card={**DEFAULT_CARD, "system_prompt": "x"})
        self.assert_rejected(both)
        neither = self.write(replace=True, card={k: v for k, v in DEFAULT_CARD.items() if k != "prompt_file"})
        self.assert_rejected(neither)

    def test_empty_or_nul_prompt(self) -> None:
        for prompt in ("   ", "a\x00b"):
            with self.subTest(prompt=prompt):
                self.assert_rejected(
                    self.write(
                        replace=True,
                        card={**DEFAULT_CARD, "system_prompt": prompt, "prompt_file": None},
                    )
                )
        self.assert_rejected(self.write(prompt="   "))

    def test_prompt_file_escapes(self) -> None:
        outside = self.root / "outside.md"
        outside.write_text("外部", encoding="utf-8")
        self.assert_rejected(self.write(card={"prompt_file": str(outside)}))
        self.assert_rejected(self.write(card={"prompt_file": "../outside.md"}))
        self.assert_rejected(self.write(card={"prompt_file": "missing.md"}))
        (self.directory / "folder.md").mkdir()
        self.assert_rejected(self.write(card={"prompt_file": "folder.md"}))
        link = self.directory / "link.md"
        link.symlink_to(outside)
        self.assert_rejected(self.write(card={"prompt_file": "link.md"}))

    def test_appearance_rules(self) -> None:
        self.assert_rejected(self.write(card={"appearance": ""}))
        self.assert_rejected(self.write(card={"appearance": str(self.directory / "appearance")}))
        self.assert_rejected(self.write(card={"appearance": "../"}))
        self.assert_rejected(self.write(card={"appearance": "missing"}))
        (self.directory / "notdir").write_text("x", encoding="utf-8")
        self.assert_rejected(self.write(card={"appearance": "notdir"}))
        self.assert_rejected(write_character_card(self.root / "characters" / "nopng", png=False))

        outside = self.root / "outside-assets"
        (outside / "idle").mkdir(parents=True)
        (outside / "idle" / "frame.png").write_bytes(b"png")
        link = self.directory / "linked"
        link.symlink_to(outside, target_is_directory=True)
        self.assert_rejected(self.write(card={"appearance": "linked"}))

    def test_appearance_dot(self) -> None:
        self.directory.mkdir(parents=True)
        (self.directory / "idle").mkdir()
        (self.directory / "idle" / "frame.png").write_bytes(b"png")
        path = self.write(card={"appearance": "."})
        card = load_character_card(path)
        self.assertEqual(card.appearance, self.directory.resolve())

    def test_emotion_actions_rules(self) -> None:
        self.assert_rejected(self.write(card={"emotion_actions": []}))
        self.assert_rejected(self.write(card={"emotion_actions": {"angry": "angry"}}))
        self.assert_rejected(self.write(card={"emotion_actions": {"happy": ""}}))
        self.assert_rejected(self.write(card={"emotion_actions": {"happy": "../x"}}))
        self.assert_rejected(self.write(card={"emotion_actions": {"happy": "."}}))
        self.assert_rejected(self.write(card={"emotion_actions": {"happy": 1}}))
        path = self.write(card={"emotion_actions": {"curious": "think"}})
        card = load_character_card(path)
        self.assertEqual(card.emotion_actions["curious"], "think")
        self.assertEqual(card.emotion_actions["happy"], "happy")

    def test_invalid_json_and_duplicate_keys(self) -> None:
        path = self.directory / "card.json"
        self.write()
        path.write_text("{not json", encoding="utf-8")
        self.assert_rejected(path)
        path.write_text(
            '{"schema_version":1,"id":"a","id":"b","version":"1","name":"n",'
            '"system_prompt":"x","appearance":"appearance"}',
            encoding="utf-8",
        )
        self.assert_rejected(path)

    def test_invalid_utf8(self) -> None:
        path = self.directory / "card.json"
        self.write()
        path.write_bytes(b'{"schema_version":1,"id":"\xff"}')
        self.assert_rejected(path)

    def test_size_limits(self) -> None:
        self.directory.mkdir(parents=True)
        path = self.directory / "card.json"
        path.write_bytes(b"{" + b" " * (MAX_CARD_BYTES + 1) + b"}")
        self.assert_rejected(path)

        path = self.write()
        (self.directory / "persona.md").write_bytes(b"x" * (MAX_PROMPT_BYTES + 1))
        self.assert_rejected(path)

    def test_deep_recursion_is_rejected(self) -> None:
        path = self.directory / "card.json"
        self.write()
        nested = "[" * 2000 + "]" * 2000
        path.write_text(
            '{"schema_version":1,"id":"a","version":"1","name":"n",'
            '"system_prompt":"x","appearance":"appearance","extra":' + nested + "}",
            encoding="utf-8",
        )
        self.assert_rejected(path)

    def test_missing_card_file(self) -> None:
        self.assert_rejected(self.directory / "card.json")


if __name__ == "__main__":
    unittest.main()
