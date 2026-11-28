"""FastAPI 应用工厂、生命周期与健康检查。"""

from collections.abc import AsyncIterator
from contextlib import asynccontextmanager

from fastapi import FastAPI, HTTPException


@asynccontextmanager
async def lifespan(app: FastAPI) -> AsyncIterator[None]:
    # 配置加载、模型初始化等启动工作后续加在这里；抛异常时 uvicorn 以非零状态退出。
    app.state.ready = True
    try:
        yield
    finally:
        app.state.ready = False


def create_app() -> FastAPI:
    app = FastAPI(title="AI 桌宠后端服务", version="0.1.0", lifespan=lifespan)
    app.state.ready = False

    @app.get("/health")
    async def health() -> dict[str, str]:
        if not app.state.ready:
            raise HTTPException(status_code=503, detail="服务骨架未就绪")
        return {"status": "ok"}

    return app


app = create_app()
