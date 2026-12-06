import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from ai_service.config import ConfigurationError, load_config, prepare_directories
from ai_service.paths import resolve_paths
from card_support import write_character_card

VALID = '[model]\nbase_url="https://example.invalid/v1"\nmodel="test"\napi_key="secret-marker"\n'


class ConfigTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.paths = resolve_paths(data_dir=Path(self.temp.name))
        self.paths.config.write_text(VALID, encoding="utf-8")

    def test_plain_key_and_repr(self):
        config = load_config(self.paths)
        self.assertEqual(config.api_key, "secret-marker")
        self.assertNotIn("secret-marker", repr(config))
        self.assertEqual(config.timeout_seconds, 60)

    def test_environment_key(self):
        self.paths.config.write_text(VALID.replace('api_key="secret-marker"', 'api_key_env="TEST_PET_KEY"'))
        with patch.dict(os.environ, {"TEST_PET_KEY": "env-secret"}):
            self.assertEqual(load_config(self.paths).api_key, "env-secret")
        with patch.dict(os.environ, {}, clear=True):
            with self.assertRaises(ConfigurationError):
                load_config(self.paths)

    def test_invalid_config_is_redacted(self):
        cases = [
            VALID + 'api_key_env="OTHER"\n',
            VALID + 'unknown="secret-marker"\n',
            VALID + 'timeout_seconds=nan\n',
            VALID + 'timeout_seconds=true\n',
            VALID.replace('model="test"', 'model=""'),
            VALID + '[logging]\nlevel="secret-marker"\n',
            VALID + 'broken="secret-marker',
        ]
        for value in cases:
            with self.subTest(value=value):
                self.paths.config.write_text(value)
                with self.assertRaises(ConfigurationError) as caught:
                    load_config(self.paths)
                self.assertNotIn("secret-marker", str(caught.exception))

    def test_context_budget_defaults(self):
        config = load_config(self.paths)
        self.assertEqual(config.context_window, 32_768)
        self.assertEqual(config.max_output_tokens, 1_024)

    def test_context_budget_custom(self):
        self.paths.config.write_text(
            VALID + "context_window=8192\nmax_output_tokens=512\n", encoding="utf-8"
        )
        config = load_config(self.paths)
        self.assertEqual(config.context_window, 8192)
        self.assertEqual(config.max_output_tokens, 512)

    def test_context_budget_invalid(self):
        cases = [
            VALID + "context_window=2048\n",
            VALID + "context_window=8192\nmax_output_tokens=7000\n",
            VALID + "max_output_tokens=0\n",
            VALID + "max_output_tokens=-1\n",
            VALID + "max_output_tokens=1024.5\n",
            VALID + "max_output_tokens=true\n",
            VALID + 'context_window="8192"\n',
        ]
        for value in cases:
            with self.subTest(value=value):
                self.paths.config.write_text(value, encoding="utf-8")
                with self.assertRaises(ConfigurationError):
                    load_config(self.paths)

    def test_missing_file(self):
        self.paths.config.unlink()
        with self.assertRaises(ConfigurationError):
            load_config(self.paths)

    def test_path_override(self):
        other = Path(self.temp.name) / "external.toml"
        paths = resolve_paths(other, self.paths.root)
        self.assertEqual(paths.config, other)
        self.assertEqual(paths.logs, self.paths.root / "logs")
        with self.assertRaises(ValueError):
            resolve_paths(Path("relative.toml"))

    def test_default_root(self):
        with patch("ai_service.paths.user_data_path", return_value=self.paths.root):
            self.assertEqual(resolve_paths().config, self.paths.config)

    def test_directories_and_failure(self):
        prepare_directories(self.paths)
        self.assertTrue(self.paths.logs.is_dir())
        self.paths.data.rmdir()
        self.paths.data.write_text("file")
        with self.assertRaises(ConfigurationError):
            prepare_directories(self.paths)


class CharacterConfigTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.paths = resolve_paths(data_dir=Path(self.temp.name))
        self.paths.config.write_text(VALID, encoding="utf-8")

    def load(self, text: str, override: Path | None = None):
        self.paths.config.write_text(text, encoding="utf-8")
        return load_config(self.paths, character_card_override=override)

    def test_absent_section_means_builtin(self):
        self.assertIsNone(self.load(VALID).character_card)

    def test_relative_card_resolved_from_config_parent(self):
        card = write_character_card(self.paths.root / "characters" / "demo")
        config = self.load(VALID + '\n[character]\ncard = "characters/demo/card.json"\n')
        self.assertEqual(config.character_card, card.resolve())

    def test_absolute_card(self):
        card = write_character_card(self.paths.root / "characters" / "demo")
        config = self.load(VALID + f'\n[character]\ncard = "{card}"\n')
        self.assertEqual(config.character_card, card.resolve())

    def test_invalid_character_sections(self):
        cases = [
            VALID + '\n[character]\ncard = "characters/missing/card.json"\n',
            'character = "not-a-table"\n' + VALID,
            VALID + "\n[character]\n",
            VALID + '\n[character]\ncard = ""\n',
            VALID + '\n[character]\ncard = 1\n',
            VALID + '\n[character]\ncard = "characters/demo/card.json"\nextra = 1\n',
        ]
        for text in cases:
            with self.subTest(text=text):
                with self.assertRaises(ConfigurationError):
                    self.load(text)

    def test_override_wins_and_skips_broken_config_card(self):
        card = write_character_card(self.paths.root / "characters" / "good")
        text = VALID + '\n[character]\ncard = "characters/missing/card.json"\n'
        config = self.load(text, override=card)
        self.assertEqual(config.character_card, card.resolve())

    def test_override_must_be_valid(self):
        with self.assertRaises(ConfigurationError):
            self.load(VALID, override=Path("relative/card.json"))
        with self.assertRaises(ConfigurationError):
            self.load(VALID, override=self.paths.root / "missing.json")

    def test_card_relative_to_external_config(self):
        external = self.paths.root / "external" / "config.toml"
        card = write_character_card(external.parent / "characters" / "demo")
        paths = resolve_paths(external, self.paths.root)
        external.write_text(VALID + '\n[character]\ncard = "characters/demo/card.json"\n', encoding="utf-8")
        config = load_config(paths)
        self.assertEqual(config.character_card, card.resolve())
