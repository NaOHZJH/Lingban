"""WebSocket 端点、消息分发与请求生成任务。"""

import asyncio
import logging
import time
from collections.abc import AsyncIterator

from fastapi import WebSocket, WebSocketDisconnect

from ..config import ServiceConfig
from ..core.context import (
    ContextBudget,
    assemble_context,
    estimate_messages_tokens,
    minimal_input_tokens,
)
from ..core.persona import Persona
from ..core.requests import (
    TERMINAL_STATUSES,
    Connection,
    ConnectionClosed,
    RequestHandle,
    RequestRegistry,
    RequestState,
    drain_tasks,
)
from ..core.sessions import Session, SessionCapacityError, SessionStore
from ..llm.base import AsyncLLM, LLMChunk, LLMError
from ..logging_setup import request_log
from ..protocol.errors import ErrorCode, ErrorScope, ProtocolError
from ..protocol.models import (
    MAX_WS_FRAME_BYTES,
    ClientMessage,
    Emotion,
    MessageType,
    done_frame,
    emotion_frame,
    error_frame,
    parse_client_message,
    text_delta_frame,
)

logger = logging.getLogger("ai_service.ws")


async def websocket_endpoint(websocket: WebSocket) -> None:
    app = websocket.scope["app"]
    state = app.state
    sessions: SessionStore = state.sessions
    registry: RequestRegistry = state.requests
    llm: AsyncLLM = state.llm
    config: ServiceConfig = state.config
    budget: ContextBudget = state.context_budget

    origin = websocket.headers.get("origin")
    if (origin is not None) :
        logger.warning(
            "ws rejected browser origin=%r client=%s",
            origin[:200],
            websocket.client
        )
        await websocket.close(code=1008, reason="不接受浏览器来源")
        return

    await websocket.accept()
    connection = Connection(websocket)
    logger.info("ws connected connection_id=%s", connection.connection_id)
    try:
        while True:
            message = await websocket.receive()
            if message["type"] == "websocket.disconnect":
                raise WebSocketDisconnect(message.get("code", 1000))
            if "text" not in message:
                # 二进制帧没有 text 字段；协议只接受文本帧，按受控关闭处理
                await websocket.close(code=1003, reason="仅支持文本帧")
                break
            raw = message["text"]
            if len(raw.encode("utf-8")) > MAX_WS_FRAME_BYTES:
                await websocket.close(code=1009, reason="消息过大")
                break

            try:
                message = parse_client_message(raw)
            except ProtocolError as error:
                await connection.send(error_frame(error))
                if error.close_after:
                    await websocket.close(code=1008, reason="协议版本不支持")
                    break
                continue

            try:
                if message.type is MessageType.USER_MESSAGE:
                    # 每条消息读取当前人格，已连接会话在切换后立即生效
                    await _handle_user_message(
                        connection, message, sessions, registry, llm, state.persona, config, budget
                    )
                else:
                    await _handle_cancel(connection, message, sessions, registry)
            except Exception:
                logger.exception("处理消息失败 connection_id=%s", connection.connection_id)
                await connection.send(
                    error_frame(
                        ProtocolError(
                            ErrorCode.INTERNAL_ERROR,
                            scope="message",
                            session_id=message.session_id,
                            request_id=message.request_id,
                        )
                    )
                )
    except (WebSocketDisconnect, RuntimeError):
        logger.info("ws disconnected connection_id=%s", connection.connection_id)
    except asyncio.CancelledError:
        raise
    finally:
        connection.closed = True
        await drain_tasks(registry.cancel_connection(connection.connection_id))
        logger.info("ws closed connection_id=%s", connection.connection_id)


async def _handle_user_message(
    connection: Connection,
    message: ClientMessage,
    sessions: SessionStore,
    registry: RequestRegistry,
    llm: AsyncLLM,
    persona: Persona,
    config: ServiceConfig,
    budget: ContextBudget,
) -> None:
    """接收 user_message：校验会话与请求 ID，创建生成任务。"""
    session = sessions.get(message.session_id)

    if session is not None and message.request_id in session.used_request_ids:
        await _send_error(connection, ErrorCode.DUPLICATE_REQUEST, message)
        return
    if session is not None and session.active_request_id is not None:
        await _send_error(connection, ErrorCode.SESSION_BUSY, message)
        return
    # 当前输入连最小上下文都放不下时拒绝；被拒绝的消息不创建、不更新会话
    if not budget.fits(minimal_input_tokens(persona.system_prompt, message.text or "")):
        await _send_error(connection, ErrorCode.INVALID_INPUT, message)
        return
    if session is None:
        try:
            session = sessions.create(message.session_id)
        except SessionCapacityError:
            await _send_error(connection, ErrorCode.RATE_LIMITED, message)
            return

    sessions.accept_request(session, message.request_id)
    request_state = RequestState(
        session_id=message.session_id,
        request_id=message.request_id,
        user_text=message.text or "",
    )
    handle = RequestHandle(
        session=session,
        state=request_state,
        connection_id=connection.connection_id,
    )
    registry.register(handle)
    connection.owned_requests.add(handle.key)
    handle.task = asyncio.create_task(
        _run_request(handle, connection, sessions, registry, session, llm, persona, config, budget),
        name=f"request:{handle.key[0]}:{handle.key[1]}",
    )
    logger.info("request accepted session_id=%s request_id=%s", handle.key[0], handle.key[1])


async def _handle_cancel(
    connection: Connection,
    message: ClientMessage,
    sessions: SessionStore,
    registry: RequestRegistry,
) -> None:
    """接收 cancel：按 (session_id, request_id) 定位并取消在途请求。"""
    session = sessions.get(message.session_id)
    if session is None:
        await _send_error(connection, ErrorCode.REQUEST_NOT_FOUND, message)
        return

    handle = registry.get(message.session_id, message.request_id)
    if handle is None:
        if message.request_id in session.used_request_ids:
            return
        await _send_error(connection, ErrorCode.REQUEST_NOT_FOUND, message)
        return

    if registry.request_cancel(handle):
        logger.info("request cancelling session_id=%s request_id=%s", message.session_id, message.request_id)


async def _send_error(
    connection: Connection,
    code: ErrorCode,
    message: ClientMessage,
    *,
    scope: ErrorScope = "message",
) -> None:
    """向连接发送一条消息级或请求级 error 帧。"""
    await connection.send(
        error_frame(
            ProtocolError(
                code,
                scope=scope,
                session_id=message.session_id,
                request_id=message.request_id,
            )
        )
    )


async def _close_stream(stream: AsyncIterator[LLMChunk]) -> None:
    """显式关闭模型流，确保提前退出时释放上游资源。"""
    aclose = getattr(stream, "aclose", None)
    if aclose is None:
        return
    try:
        await aclose()
    except Exception:
        logger.debug("关闭模型流失败", exc_info=True)


async def _run_request(
    handle: RequestHandle,
    connection: Connection,
    sessions: SessionStore,
    registry: RequestRegistry,
    session: Session,
    llm: AsyncLLM,
    persona: Persona,
    config: ServiceConfig,
    budget: ContextBudget,
) -> None:
    """执行一次生成：组装上下文、流式产出并提交历史，处理各终态。"""
    handle.started = True
    state = handle.state
    started = time.monotonic()
    usage: dict[str, int] | None = None
    prompt_tokens_estimated = 0
    try:
        if handle.cancel_requested:
            raise asyncio.CancelledError
        messages = assemble_context(persona.system_prompt, session.messages, state.user_text, budget)
        prompt_tokens_estimated = estimate_messages_tokens(messages)
        stream = llm.stream(messages)
        try:
            async with asyncio.timeout(config.timeout_seconds):
                async for chunk in stream:
                    if handle.cancel_requested:
                        raise asyncio.CancelledError
                    if chunk.usage is not None:
                        usage = {**(usage or {}), **chunk.usage}
                    if chunk.text:
                        seq = state.next_seq
                        state.next_seq += 1
                        state.assistant_buffer += chunk.text
                        sent = await connection.send(
                            text_delta_frame(state.session_id, state.request_id, seq, chunk.text)
                        )
                        if not sent:
                            raise ConnectionClosed
                    if chunk.emotion is not None:
                        state.emotion = Emotion.normalize(chunk.emotion).value
        finally:
            await _close_stream(stream)

        if handle.cancel_requested:
            raise asyncio.CancelledError
        if not state.assistant_buffer:
            raise LLMError("模型未返回内容", code=ErrorCode.INTERNAL_ERROR)

        emotion = Emotion.normalize(state.emotion).value
        state.emotion = emotion
        sessions.commit_turn(session, state.request_id, state.user_text, state.assistant_buffer, emotion)
        handle.mark_terminal("completed")
        await connection.send_terminal(emotion_frame(state.session_id, state.request_id, emotion))
        await connection.send_terminal(done_frame(state.session_id, state.request_id, "completed"))
        logger.info(
            "request completed session_id=%s request_id=%s duration_ms=%d",
            state.session_id,
            state.request_id,
            (time.monotonic() - started) * 1000,
        )
    except asyncio.CancelledError:
        if handle.status in TERMINAL_STATUSES:
            raise
        sessions.clear_active(session, state.request_id)
        handle.mark_terminal("cancelled")
        if handle.cancel_requested and not connection.closed:
            await connection.send_terminal(done_frame(state.session_id, state.request_id, "cancelled"))
        logger.info("request cancelled session_id=%s request_id=%s", state.session_id, state.request_id)
    except TimeoutError:
        sessions.clear_active(session, state.request_id)
        handle.mark_terminal("failed", error_code=ErrorCode.MODEL_TIMEOUT.value)
        if not connection.closed:
            await connection.send_terminal(
                error_frame(
                    ProtocolError(
                        ErrorCode.MODEL_TIMEOUT,
                        scope="request",
                        session_id=state.session_id,
                        request_id=state.request_id,
                    )
                )
            )
        logger.warning("request timeout session_id=%s request_id=%s", state.session_id, state.request_id)
    except LLMError as error:
        sessions.clear_active(session, state.request_id)
        handle.mark_terminal("failed", error_code=error.code.value)
        if not connection.closed:
            await connection.send_terminal(
                error_frame(
                    ProtocolError(
                        error.code,
                        scope="request",
                        session_id=state.session_id,
                        request_id=state.request_id,
                    )
                )
            )
        logger.warning(
            "request model error session_id=%s request_id=%s code=%s",
            state.session_id,
            state.request_id,
            error.code.value,
        )
    except ConnectionClosed:
        sessions.clear_active(session, state.request_id)
        handle.mark_terminal("failed", error_code=ErrorCode.INTERNAL_ERROR.value)
        logger.info("request connection closed session_id=%s request_id=%s", state.session_id, state.request_id)
    except Exception:
        logger.exception("request failed session_id=%s request_id=%s", state.session_id, state.request_id)
        sessions.clear_active(session, state.request_id)
        handle.mark_terminal("failed", error_code=ErrorCode.INTERNAL_ERROR.value)
        if not connection.closed:
            await connection.send_terminal(
                error_frame(
                    ProtocolError(
                        ErrorCode.INTERNAL_ERROR,
                        scope="request",
                        session_id=state.session_id,
                        request_id=state.request_id,
                    )
                )
            )
    finally:
        registry.remove(handle)
        connection.owned_requests.discard(handle.key)
        if handle.state.finished_at is None:
            handle.mark_terminal(handle.status if handle.status in TERMINAL_STATUSES else "failed")
        request_log(
            session_id=state.session_id,
            request_id=state.request_id,
            status=state.status,
            error_code=state.error_code,
            duration_ms=int((time.monotonic() - started) * 1000),
            input_chars=len(state.user_text),
            prompt_tokens_estimated=prompt_tokens_estimated,
            usage=usage,
        )
