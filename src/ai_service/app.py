"""FastAPI 应用工厂、生命周期、健康检查与 WebSocket 接入。"""

import logging
from contextlib import asynccontextmanager
from collections.abc import AsyncIterator

from fastapi import FastAPI, HTTPException, WebSocket

from .api.ws import websocket_endpoint
from .config import load_config, prepare_directories
from .core.context import ContextBudget
from .core.persona import load_persona
from .core.requests import RequestRegistry, drain_tasks
from .core.sessions import SessionStore
from .llm.base import AsyncLLM
from .llm.openai_compat import OpenAICompatibleLLM
from .logging_setup import close_logging, configure_logging
from .paths import ServicePaths, resolve_paths


def create_app(paths: ServicePaths | None = None, llm: AsyncLLM | None = None) -> FastAPI:
    @asynccontextmanager
    async def lifespan(app: FastAPI) -> AsyncIterator[None]:
        selected = paths if paths is not None else resolve_paths()
        owns_llm = llm is None
        sessions: SessionStore | None = None
        handlers: list[tuple[str, logging.Handler]] = []
        registry = RequestRegistry()
        try:
            config = load_config(selected)
            prepare_directories(selected)
            persona = load_persona(selected.resources)
            sessions = SessionStore(
                persona_id=persona.persona_id,
                persona_version=persona.version,
            )

            app.state.paths = selected
            app.state.config = config
            app.state.persona = persona
            app.state.sessions = sessions
            app.state.requests = registry
            app.state.context_budget = ContextBudget.from_config(config)
            app.state.llm = llm if llm is not None else OpenAICompatibleLLM(config)
            handlers = configure_logging(selected, config.log_level)
            app.state.log_handlers = handlers
            app.state.ready = True
            yield
        finally:
            app.state.ready = False
            try:
                await drain_tasks(registry.cancel_all())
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

    @app.get("/health")
    async def health() -> dict[str, str]:
        if not app.state.ready:
            raise HTTPException(status_code=503, detail="服务未就绪")
        return {"status": "ok"}

    @app.websocket("/ws")
    async def ws(websocket: WebSocket) -> None:
        await websocket_endpoint(websocket)

    return app


app = create_app()
