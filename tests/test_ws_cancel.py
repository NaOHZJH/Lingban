"""请求取消、任务跟踪与流关闭回归测试。"""

import asyncio
import gc
import unittest
from types import SimpleNamespace

from ai_service.api.ws import _handle_cancel, _handle_user_message, _run_request
from ai_service.core.context import ContextBudget
from ai_service.core.persona import Persona
from ai_service.core.requests import (
    Connection,
    RequestHandle,
    RequestRegistry,
    RequestState,
    drain_tasks,
)
from ai_service.core.sessions import SessionStore
from ai_service.llm.base import LLMChunk
from ai_service.protocol.models import ClientMessage, MessageType


class RecordingWebSocket:
    def __init__(self, *, fail: bool = False) -> None:
        self.frames: list[dict] = []
        self.fail = fail

    async def send_json(self, frame: dict) -> None:
        if self.fail:
            raise OSError("连接已断开")
        self.frames.append(frame)


class BlockingWebSocket:
    async def send_json(self, frame: dict) -> None:
        await asyncio.Event().wait()


def make_sessions() -> SessionStore:
    return SessionStore(persona_id="persona", persona_version="1")


class PreStartCancelTest(unittest.IsolatedAsyncioTestCase):
    async def test_cancel_before_task_starts_cleans_up_and_sends_cancelled(self) -> None:
        websocket = RecordingWebSocket()
        connection = Connection(websocket)
        sessions = make_sessions()
        registry = RequestRegistry()
        config = SimpleNamespace(timeout_seconds=5)

        message = ClientMessage(MessageType.USER_MESSAGE, "sess_1", "req_1", "你好")
        await _handle_user_message(
            connection, message, sessions, registry, object(), Persona("p", "1", "角色", "system"), config,
            ContextBudget(10_000),
        )
        handle = registry.get("sess_1", "req_1")
        self.assertIsNotNone(handle)
        self.assertFalse(handle.started)
        session = sessions.get("sess_1")
        self.assertEqual(session.active_request_id, "req_1")

        cancel = ClientMessage(MessageType.CANCEL, "sess_1", "req_1")
        await _handle_cancel(connection, cancel, sessions, registry)
        await handle.task

        self.assertIsNone(session.active_request_id)
        self.assertIsNone(registry.get("sess_1", "req_1"))
        done_frames = [frame for frame in websocket.frames if frame["type"] == "done"]
        self.assertEqual(len(done_frames), 1)
        self.assertEqual(done_frames[0]["payload"]["status"], "cancelled")
        self.assertFalse([frame for frame in websocket.frames if frame["type"] == "text_delta"])


class TaskTrackingTest(unittest.IsolatedAsyncioTestCase):
    async def test_cleanup_tracks_terminal_and_running_tasks(self) -> None:
        registry = RequestRegistry()
        gate = asyncio.Event()

        async def finish() -> None:
            await gate.wait()

        terminal_session = SimpleNamespace(active_request_id=None)
        terminal = RequestHandle(terminal_session, RequestState("s1", "r1", "x"), "conn_1")
        terminal.mark_terminal("completed")
        terminal.task = asyncio.create_task(finish())

        active_session = SimpleNamespace(active_request_id="r2")
        active = RequestHandle(active_session, RequestState("s2", "r2", "x"), "conn_1")
        active.task = asyncio.create_task(finish())

        registry.register(terminal)
        registry.register(active)

        tasks = registry.cancel_connection("conn_1")

        self.assertIn(terminal.task, tasks)
        self.assertIn(active.task, tasks)
        self.assertIsNone(registry.get("s1", "r1"))
        self.assertIsNone(registry.get("s2", "r2"))
        self.assertIsNone(active_session.active_request_id)

        await asyncio.sleep(0)
        self.assertFalse(terminal.task.cancelled())
        self.assertTrue(active.task.cancelled())

        gate.set()
        await asyncio.wait(tasks, timeout=1)

    async def test_shutdown_tracks_terminal_running_task(self) -> None:
        registry = RequestRegistry()
        gate = asyncio.Event()

        async def finish() -> None:
            await gate.wait()

        handle = RequestHandle(SimpleNamespace(active_request_id=None), RequestState("s1", "r1", "x"), "conn_1")
        handle.mark_terminal("completed")
        handle.task = asyncio.create_task(finish())
        registry.register(handle)

        tasks = registry.cancel_all()

        self.assertIn(handle.task, tasks)
        self.assertIsNone(registry.get("s1", "r1"))
        gate.set()
        await asyncio.wait(tasks, timeout=1)

    async def test_drain_tasks_cancels_and_awaits_pending(self) -> None:
        cancelled = asyncio.Event()

        async def stubborn() -> None:
            try:
                await asyncio.sleep(3600)
            except asyncio.CancelledError:
                cancelled.set()
                raise

        task = asyncio.create_task(stubborn())
        await asyncio.sleep(0)

        await drain_tasks([task], timeout=0.01)

        self.assertTrue(task.cancelled())
        self.assertTrue(cancelled.is_set())

    async def test_drain_tasks_retrieves_completed_exception(self) -> None:
        async def fail() -> None:
            raise RuntimeError("boom")

        loop = asyncio.get_running_loop()
        errors: list[dict] = []
        previous = loop.get_exception_handler()
        loop.set_exception_handler(lambda _loop, context: errors.append(context))
        try:
            task = asyncio.create_task(fail())
            await drain_tasks([task], timeout=1)
            del task
            gc.collect()
        finally:
            loop.set_exception_handler(previous)

        self.assertEqual(errors, [])


class TerminalSendTest(unittest.IsolatedAsyncioTestCase):
    async def test_send_terminal_is_bounded(self) -> None:
        connection = Connection(BlockingWebSocket())
        result = await connection.send_terminal({"type": "done"}, timeout=0.01)
        self.assertFalse(result)
        self.assertTrue(connection.closed)


class _ClosingLLM:
    def __init__(self) -> None:
        self.pulled = 0
        self.closed = False

    async def stream(self, messages):
        try:
            self.pulled += 1
            yield LLMChunk(text="a")
            self.pulled += 1
            yield LLMChunk(text="b")
        finally:
            self.closed = True


class StreamCloseTest(unittest.IsolatedAsyncioTestCase):
    async def test_stream_is_closed_when_connection_fails_mid_stream(self) -> None:
        sessions = make_sessions()
        session = sessions.create("sess_1")
        sessions.accept_request(session, "req_1")
        connection = Connection(RecordingWebSocket(fail=True))
        registry = RequestRegistry()
        state = RequestState("sess_1", "req_1", "你好")
        handle = RequestHandle(session, state, connection.connection_id)
        registry.register(handle)
        llm = _ClosingLLM()

        await _run_request(
            handle,
            connection,
            sessions,
            registry,
            session,
            llm,
            Persona("p", "1", "角色", "system"),
            SimpleNamespace(timeout_seconds=5),
            ContextBudget(10_000),
        )

        self.assertTrue(llm.closed)
        self.assertEqual(llm.pulled, 1)
        self.assertIsNone(registry.get("sess_1", "req_1"))
        self.assertIsNone(session.active_request_id)
        self.assertEqual(state.status, "failed")


if __name__ == "__main__":
    unittest.main()
