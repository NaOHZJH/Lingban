import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from ai_service.config import ConfigurationError, load_config, prepare_directories
from ai_service.paths import resolve_paths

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

    def test_platform_section_is_ignored(self):
        self.paths.config.write_text(
            VALID + '[platform]\npet = "D:/pets/fish"\npets = ["D:/pets/fish"]\n', encoding="utf-8"
        )
        self.assertEqual(load_config(self.paths).api_key, "secret-marker")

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
