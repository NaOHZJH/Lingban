"""FastAPI 应用工厂、生命周期、健康检查、关闭控制与 WebSocket 接入。"""

import logging
from contextlib import asynccontextmanager
from collections.abc import AsyncIterator
from pathlib import Path

from fastapi import FastAPI, HTTPException, Request, WebSocket

from .api.ws import websocket_endpoint
from .config import ConfigurationError, load_config, prepare_directories
from .core.context import ContextBudget, minimal_input_tokens
from .core.persona import load_persona
from .core.requests import RequestRegistry, drain_tasks
from .core.sessions import SessionStore
from .llm.base import AsyncLLM
from .llm.openai_compat import OpenAICompatibleLLM
from .logging_setup import close_logging, configure_logging
from .paths import ServicePaths, resolve_paths


def create_app(
    paths: ServicePaths | None = None,
    llm: AsyncLLM | None = None,
    character_card: Path | None = None,
) -> FastAPI:
    @asynccontextmanager
    async def lifespan(app: FastAPI) -> AsyncIterator[None]:
        selected = paths if paths is not None else resolve_paths()
        owns_llm = llm is None
        sessions: SessionStore | None = None
        handlers: list[tuple[str, logging.Handler]] = []
        registry = RequestRegistry()
        try:
            config = load_config(selected, character_card_override=character_card)
            prepare_directories(selected)
            persona = load_persona(selected.resources, config.character_card)
            budget = ContextBudget.from_config(config)
            needed = minimal_input_tokens(persona.system_prompt, "")
            if not budget.fits(needed):
                raise ConfigurationError(
                    f"角色 {persona.persona_id} 的提示词超出上下文预算："
                    f"估算 {needed} tokens，可用 {budget.prompt_tokens}；"
                    "请缩短提示词，或增大 model.context_window / 减小 model.max_output_tokens"
                )
            sessions = SessionStore(
                persona_id=persona.persona_id,
                persona_version=persona.version,
            )

            app.state.paths = selected
            app.state.config = config
            app.state.persona = persona
            app.state.sessions = sessions
            app.state.requests = registry
            app.state.context_budget = budget
            app.state.llm = llm if llm is not None else OpenAICompatibleLLM(config)
            handlers = configure_logging(selected, config.log_level)
            app.state.log_handlers = handlers
            app.state.ready = True
            yield
        finally:
            app.state.ready = False
            try:
                # 关闭阶段等待在途任务的上限收短：父进程最多等待 5 秒后强杀，
                # 1.5 秒（最坏两轮共 3 秒）为资源清理留出余量。
                await drain_tasks(registry.cancel_all(), timeout=1.5)
            finally:
                # drain 自身被取消时也必须清空会话
                if sessions is not None:
                    sessions.clear()
                try:
                    if owns_llm:
                        service_llm = getattr(app.state, "llm", None)
                        if service_llm is not None:
                            await service_llm.aclose()
                finally:
                    close_logging(handlers)
                    app.state.config = None

    app = FastAPI(title="AI 桌宠后端服务", version="0.1.0", lifespan=lifespan)
    app.state.ready = False
    app.state.request_shutdown = None

    @app.get("/health")
    async def health() -> dict[str, str]:
        if not app.state.ready:
            raise HTTPException(status_code=503, detail="服务未就绪")
        return {"status": "ok"}

    @app.post("/shutdown")
    async def shutdown(request: Request) -> dict[str, str]:
        """父进程请求优雅关闭；响应返回后由 uvicorn 执行 lifespan 清理并退出。"""
        if request.headers.get("origin") is not None:
            # 浏览器发起的跨源请求必带 Origin；原生客户端不带
            raise HTTPException(status_code=403, detail="不接受浏览器来源")
        callback = app.state.request_shutdown
        if not app.state.ready or callback is None:
            raise HTTPException(status_code=503, detail="服务未就绪")
        callback()
        return {"status": "shutting_down"}

    @app.websocket("/ws")
    async def ws(websocket: WebSocket) -> None:
        await websocket_endpoint(websocket)

    return app


app = create_app()
