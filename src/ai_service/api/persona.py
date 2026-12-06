"""HTTP 人格查询与切换接口。"""

import json
import logging
from typing import Any

from fastapi import APIRouter, HTTPException, Request

from ..core.context import minimal_input_tokens
from ..core.persona import Persona, PersonaValidationError, make_persona

logger = logging.getLogger("ai_service.persona")

MAX_PERSONA_BODY_BYTES = 512 * 1024
_REQUIRED_FIELDS = frozenset({"id", "version", "system_prompt"})

router = APIRouter()


class _DuplicateKeyError(ValueError):
    """JSON 对象中出现重复键。"""


def _reject_duplicate_keys(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise _DuplicateKeyError(key)
        result[key] = value
    return result


def _require_control(state: Any) -> None:
    if not state.control_enabled:
        raise HTTPException(status_code=503, detail="控制面未启用")
    if not state.ready:
        raise HTTPException(status_code=503, detail="服务未就绪")


async def _read_limited_body(request: Request) -> bytes:
    """读取请求体；声明或实际长度超过上限时返回 413。"""
    content_length = request.headers.get("content-length")
    if content_length is not None:
        try:
            declared = int(content_length)
        except ValueError:
            raise HTTPException(status_code=400, detail="Content-Length 无效") from None
        if declared > MAX_PERSONA_BODY_BYTES:
            raise HTTPException(status_code=413, detail="请求体过大")

    chunks: list[bytes] = []
    total = 0
    async for chunk in request.stream():
        total += len(chunk)
        if total > MAX_PERSONA_BODY_BYTES:
            raise HTTPException(status_code=413, detail="请求体过大")
        chunks.append(chunk)
    return b"".join(chunks)


def _parse_body(body: bytes) -> dict[str, Any]:
    try:
        text = body.decode("utf-8")
    except UnicodeDecodeError:
        raise HTTPException(status_code=400, detail="请求体不是有效 UTF-8") from None
    try:
        payload = json.loads(text, object_pairs_hook=_reject_duplicate_keys)
    except (json.JSONDecodeError, _DuplicateKeyError, RecursionError):
        raise HTTPException(status_code=400, detail="请求体不是合法 JSON 或包含重复键") from None
    if not isinstance(payload, dict):
        raise HTTPException(status_code=400, detail="请求体必须为 JSON 对象")
    if set(payload) != _REQUIRED_FIELDS:
        raise HTTPException(
            status_code=400,
            detail="请求体必须且只能包含 id、version、system_prompt",
        )
    return payload


@router.get("/persona")
async def get_persona(request: Request) -> dict[str, str]:
    state = request.app.state
    if request.headers.get("origin") is not None:
        raise HTTPException(status_code=403, detail="不接受浏览器来源")
    _require_control(state)
    persona: Persona = state.persona
    return {"persona_id": persona.persona_id, "persona_version": persona.version}


@router.post("/persona")
async def switch_persona(request: Request) -> dict[str, Any]:
    state = request.app.state
    if request.headers.get("origin") is not None:
        # 浏览器发起的跨源请求必带 Origin；原生客户端不带
        raise HTTPException(status_code=403, detail="不接受浏览器来源")
    _require_control(state)

    payload = _parse_body(await _read_limited_body(request))
    try:
        persona = make_persona(payload["id"], payload["version"], payload["system_prompt"])
    except PersonaValidationError as error:
        raise HTTPException(status_code=400, detail=str(error)) from None

    estimated = minimal_input_tokens(persona.system_prompt, "")
    budget = state.context_budget
    if not budget.fits(estimated):
        raise HTTPException(
            status_code=422,
            detail=f"人格超出上下文预算：估算 {estimated} token，可用 {budget.prompt_tokens} token",
        )

    async with state.persona_lock:
        # 读取请求体期间可能已进入关闭流程，切换前再次确认控制面可用
        _require_control(state)
        if len(state.requests) > 0:
            raise HTTPException(status_code=409, detail="存在在途请求，无法切换人格")
        cleared = state.sessions.set_persona(persona.persona_id, persona.version)
        state.persona = persona

    logger.info(
        "persona switched persona_id=%s persona_version=%s sessions_cleared=%d",
        persona.persona_id,
        persona.version,
        cleared,
    )
    return {
        "status": "ok",
        "persona_id": persona.persona_id,
        "persona_version": persona.version,
        "sessions_cleared": cleared,
    }
