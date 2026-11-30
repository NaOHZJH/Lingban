"""文件日志与结构化请求记录。

把 ai_service 的应用事件日志落盘到用户数据目录的 logs 下，并为每个请求
输出一条 JSON 记录（仅元数据，不含对话正文）。仅使用标准库 logging，
滚动策略使用固定默认值，不新增配置字段。
"""

import json
import logging
from logging.handlers import RotatingFileHandler

from .paths import ServicePaths

APP_LOG_NAME = "ai_service.log"
REQUEST_LOG_NAME = "requests.jsonl"
REQUEST_LOGGER = "ai_service.request"

_MAX_BYTES = 5 * 1024 * 1024
_BACKUP_COUNT = 3
_TEXT_FORMAT = "%(asctime)s %(levelname)s %(name)s %(message)s"


def _remove_file_handler(logger: logging.Logger, target: str) -> None:
    for handler in list(logger.handlers):
        if isinstance(handler, logging.FileHandler) and getattr(handler, "baseFilename", None) == target:
            logger.removeHandler(handler)
            handler.close()


def configure_logging(paths: ServicePaths, level: str) -> list[tuple[str, logging.Handler]]:
    """给应用日志与请求记录各挂一个滚动文件 handler，返回 (logger名, handler)。"""
    app_logger = logging.getLogger("ai_service")
    request_logger = logging.getLogger(REQUEST_LOGGER)

    app_file = str(paths.logs / APP_LOG_NAME)
    request_file = str(paths.logs / REQUEST_LOG_NAME)

    # 幂等：先移除指向同一文件的旧 handler，避免重复添加
    _remove_file_handler(app_logger, app_file)
    _remove_file_handler(request_logger, request_file)

    app_logger.setLevel(level)
    app_handler = RotatingFileHandler(app_file, maxBytes=_MAX_BYTES, backupCount=_BACKUP_COUNT, encoding="utf-8")
    app_handler.setFormatter(logging.Formatter(_TEXT_FORMAT))
    app_logger.addHandler(app_handler)

    request_handler = None
    try:
        request_handler = RotatingFileHandler(
            request_file, maxBytes=_MAX_BYTES, backupCount=_BACKUP_COUNT, encoding="utf-8"
        )
        request_handler.setFormatter(logging.Formatter("%(message)s"))
        request_logger.setLevel(level)
        request_logger.propagate = False
        request_logger.addHandler(request_handler)
    except Exception:
        # 第二个 handler 创建失败时回滚已挂载的 handler，避免泄漏文件句柄
        if request_handler is not None:
            request_handler.close()
        app_logger.removeHandler(app_handler)
        app_handler.close()
        raise

    return [
        (app_logger.name, app_handler),
        (request_logger.name, request_handler),
    ]


def close_logging(pairs: list[tuple[str, logging.Handler]]) -> None:
    """关闭并移除生命周期中挂载的 handler，释放文件句柄。"""
    for name, handler in pairs:
        logger = logging.getLogger(name)
        if handler in logger.handlers:
            logger.removeHandler(handler)
        handler.flush()
        handler.close()


def request_log(**fields) -> None:
    """写一条请求记录；字段仅限元数据，不得包含对话正文。"""
    logging.getLogger(REQUEST_LOGGER).info(json.dumps(fields, ensure_ascii=False, default=str))
