"""FastAPI 应用工厂、启动配置与健康检查。"""
import logging
from contextlib import asynccontextmanager
from fastapi import FastAPI, HTTPException
from .config import load_config, prepare_directories
from .paths import ServicePaths, resolve_paths


def create_app(paths: ServicePaths | None = None) -> FastAPI:
    @asynccontextmanager
    async def lifespan(app: FastAPI):
        selected = paths if paths is not None else resolve_paths()
        config = load_config(selected)
        prepare_directories(selected)
        app.state.paths = selected
        app.state.config = config
        logging.getLogger("ai_service").setLevel(config.log_level)
        app.state.ready = True
        try:
            yield
        finally:
            app.state.ready = False
            app.state.config = None

    app = FastAPI(title="AI 桌宠后端服务", version="0.1.0", lifespan=lifespan)
    app.state.ready = False

    @app.get("/health")
    async def health():
        if not app.state.ready:
            raise HTTPException(status_code=503, detail="服务未就绪")
        return {"status": "ok"}

    return app


app = create_app()
