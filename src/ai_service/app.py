"""FastAPI 应用工厂、生命周期、健康检查与 WebSocket 接入。"""

import asyncio
from contextlib import asynccontextmanager
from collections.abc import AsyncIterator

from fastapi import FastAPI, HTTPException, WebSocket

from .api.ws import websocket_endpoint
from .config import load_config, prepare_directories
from .core.persona import load_persona
from .core.requests import RequestRegistry
from .core.sessions import SessionStore
from .llm.base import AsyncLLM
from .llm.openai_compat import OpenAICompatibleLLM
from .logging_setup import close_logging, configure_logging
from .paths import ServicePaths, resolve_paths


def create_app(paths: ServicePaths | None = None, llm: AsyncLLM | None = None) -> FastAPI:
    @asynccontextmanager
    async def lifespan(app: FastAPI) -> AsyncIterator[None]:
        selected = paths if paths is not None else resolve_paths()
        config = load_config(selected)
        prepare_directories(selected)
        persona = load_persona(selected.resources)
        sessions = SessionStore(
            persona_id=persona.persona_id,
            persona_version=persona.version,
        )
        registry = RequestRegistry()

        app.state.paths = selected
        app.state.config = config
        app.state.persona = persona
        app.state.sessions = sessions
        app.state.requests = registry
        app.state.llm = llm if llm is not None else OpenAICompatibleLLM(config)
        app.state.log_handlers = configure_logging(selected, config.log_level)
        app.state.ready = True
        try:
            yield
        finally:
            app.state.ready = False
            tasks = registry.cancel_all()
            if tasks:
                try:
                    await asyncio.wait(tasks, timeout=5)
                except asyncio.CancelledError:
                    for task in tasks:
                        task.cancel()
                    raise
            sessions.clear()
            app.state.config = None
            app.state.ready = False
            close_logging(app.state.log_handlers)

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
