# -*- mode: python ; coding: utf-8 -*-
"""ai_service 单文件打包配置；产物名固定 ai_service.exe，与 platform.exe 同级。"""
from pathlib import Path

from PyInstaller.utils.hooks import collect_submodules

ROOT = Path(SPECPATH).resolve().parent  # 仓库根: packaging/ 的上一级
datas = [(str(ROOT / "src" / "ai_service" / "resources"), "ai_service/resources")]
hiddenimports = (
    collect_submodules("uvicorn")
    + collect_submodules("openai")
    + collect_submodules("websockets")
    + ["anyio._backends._asyncio"]
)

a = Analysis(
    [str(ROOT / "packaging" / "entry.py")],
    pathex=[str(ROOT / "src")],
    binaries=[],
    datas=datas,
    hiddenimports=hiddenimports,
    hookspath=[],
    hooksconfig={},
    runtime_hooks=[],
    excludes=["ai_service.tests", "ai_service.tools"],
    noarchive=False,
)
pyz = PYZ(a.pure)
exe = EXE(
    pyz,
    a.scripts,
    a.binaries,
    a.datas,
    [],
    name="ai_service",
    debug=False,
    bootloader_ignore_signals=False,
    strip=False,
    upx=False,
    console=True,
    disable_windowed_traceback=False,
    argv_emulation=False,
    target_arch=None,
    codesign_identity=None,
    entitlements_file=None,
)
