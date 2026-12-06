"""打包入口（PyInstaller / Nuitka 共用）：保持 ai_service 包上下文，复用 python -m ai_service。"""
import os
import sys

# 被 CREATE_NO_WINDOW 拉起或 windowed 构建时标准流可能为 None，uvicorn 日志需要可写对象
if sys.stdout is None:
    sys.stdout = open(os.devnull, "w", encoding="utf-8")
if sys.stderr is None:
    sys.stderr = open(os.devnull, "w", encoding="utf-8")

from ai_service.__main__ import main

if __name__ == "__main__":
    sys.exit(main())
