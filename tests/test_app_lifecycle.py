"""应用生命周期资源归属与清理回归测试。"""

import asyncio
import logging
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock, patch

from test_config import VALID

from ai_service.app import create_app
from ai_service.config import ConfigurationError, ServiceConfig
from ai_service.llm.base import LLMChunk
from ai_service.llm.openai_compat import OpenAICompatibleLLM
from ai_service.paths import resolve_paths
from card_support import write_character_card


class _InjectedLLM:
    def __init__(self) -> None:
        self.closed = False

    async def stream(self, messages):
        if False:
            yield LLMChunk()

    async def aclose(self) -> None:
        self.closed = True


class AppLifecycleTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.paths = resolve_paths(data_dir=Path(temporary.name))
        self.paths.config.write_text(VALID, encoding="utf-8")

    async def test_service_created_llm_is_closed_on_exit(self) -> None:
        app = create_app(self.paths)
        with patch.object(OpenAICompatibleLLM, "aclose", new_callable=AsyncMock) as close:
            async with app.router.lifespan_context(app):
                self.assertIsInstance(app.state.llm, OpenAICompatibleLLM)
            close.assert_awaited_once()

    async def test_injected_llm_is_not_closed(self) -> None:
        injected = _InjectedLLM()
        app = create_app(self.paths, llm=injected)
        async with app.router.lifespan_context(app):
            self.assertIs(app.state.llm, injected)
        self.assertFalse(injected.closed)

    async def test_service_created_llm_is_closed_when_logging_fails(self) -> None:
        app = create_app(self.paths)
        with (
            patch.object(OpenAICompatibleLLM, "aclose", new_callable=AsyncMock) as close,
            patch("ai_service.app.configure_logging", side_effect=PermissionError("日志初始化失败")),
        ):
            with self.assertRaises(PermissionError):
                async with app.router.lifespan_context(app):
                    pass
            close.assert_awaited_once()

        self.assertFalse(app.state.ready)

    async def test_cancelled_exit_still_cleans_up(self) -> None:
        app = create_app(self.paths)
        entered = asyncio.Event()
        with patch.object(OpenAICompatibleLLM, "aclose", new_callable=AsyncMock) as close:
            async def run() -> None:
                async with app.router.lifespan_context(app):
                    app.state.sessions.create("sess_1")
                    entered.set()
                    await asyncio.Event().wait()

            task = asyncio.create_task(run())
            await entered.wait()
            task.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await task

            close.assert_awaited_once()

        self.assertFalse(app.state.ready)
        self.assertEqual(len(app.state.sessions), 0)
        file_handlers = [
            handler
            for name in ("ai_service", "ai_service.request")
            for handler in logging.getLogger(name).handlers
            if isinstance(handler, logging.FileHandler)
        ]
        self.assertEqual(file_handlers, [])

    async def test_cancelled_during_drain_still_clears_sessions(self) -> None:
        app = create_app(self.paths)
        draining = asyncio.Event()

        async def blocking_drain(tasks, *, timeout: float = 5.0) -> None:
            draining.set()
            await asyncio.Event().wait()

        with (
            patch("ai_service.app.drain_tasks", new=blocking_drain),
            patch.object(OpenAICompatibleLLM, "aclose", new_callable=AsyncMock) as close,
        ):
            async def run() -> None:
                async with app.router.lifespan_context(app):
                    app.state.sessions.create("sess_1")

            task = asyncio.create_task(run())
            await draining.wait()
            task.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await task

            close.assert_awaited_once()

        self.assertFalse(app.state.ready)
        self.assertEqual(len(app.state.sessions), 0)


class CharacterCardLifecycleTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.paths = resolve_paths(data_dir=Path(temporary.name))
        self.paths.config.write_text(VALID, encoding="utf-8")

    def configured(self, card_line: str, extra: str = "") -> None:
        self.paths.config.write_text(
            VALID + extra + f'\n[character]\ncard = "{card_line}"\n', encoding="utf-8"
        )

    async def test_card_populates_persona_and_sessions(self) -> None:
        card = write_character_card(self.paths.root / "characters" / "demo")
        self.configured("characters/demo/card.json")
        app = create_app(self.paths, llm=_InjectedLLM())
        async with app.router.lifespan_context(app):
            self.assertEqual(app.state.persona.persona_id, "demo")
            self.assertEqual(app.state.persona.name, "测试角色")
            self.assertEqual(app.state.persona.system_prompt, "你是测试角色。")
            session = app.state.sessions.create("sess_1")
            self.assertEqual(session.persona_id, "demo")
            self.assertEqual(session.persona_version, "1")

    async def test_override_card_wins_over_broken_config_card(self) -> None:
        card = write_character_card(self.paths.root / "characters" / "good")
        self.configured("characters/missing/card.json")
        app = create_app(self.paths, llm=_InjectedLLM(), character_card=card)
        async with app.router.lifespan_context(app):
            self.assertEqual(app.state.persona.persona_id, "demo")

    async def test_invalid_card_fails_startup(self) -> None:
        card = write_character_card(self.paths.root / "characters" / "demo")
        card.write_text("{not json", encoding="utf-8")
        self.configured("characters/demo/card.json")
        app = create_app(self.paths, llm=_InjectedLLM())
        with self.assertRaises(ConfigurationError):
            async with app.router.lifespan_context(app):
                self.fail("must not start")
        self.assertFalse(app.state.ready)

    async def test_persona_over_budget_fails_startup(self) -> None:
        write_character_card(
            self.paths.root / "characters" / "demo",
            replace=True,
            card={
                "schema_version": 1,
                "id": "demo",
                "version": "1",
                "name": "大提示词",
                "system_prompt": "你" * 3000,
                "appearance": "appearance",
            },
        )
        self.configured(
            "characters/demo/card.json",
            extra="context_window = 4096\nmax_output_tokens = 1024\n",
        )
        app = create_app(self.paths, llm=_InjectedLLM())
        with self.assertRaises(ConfigurationError) as caught:
            async with app.router.lifespan_context(app):
                self.fail("must not start")
        self.assertIn("上下文预算", str(caught.exception))
        self.assertNotIn("你" * 20, str(caught.exception))

    async def test_builtin_persona_still_works(self) -> None:
        app = create_app(self.paths, llm=_InjectedLLM())
        async with app.router.lifespan_context(app):
            self.assertEqual(app.state.persona.persona_id, "lingban")
            self.assertEqual(app.state.persona.name, "灵伴")


class ClientOwnershipTest(unittest.IsolatedAsyncioTestCase):
    async def test_injected_client_is_not_closed(self) -> None:
        close = AsyncMock()
        llm = OpenAICompatibleLLM(
            ServiceConfig(base_url="https://example.invalid/v1", model="m", api_key="k"),
            client=SimpleNamespace(close=close),
        )

        await llm.aclose()

        close.assert_not_awaited()


if __name__ == "__main__":
    unittest.main()
