# -*- mode: python ; coding: utf-8 -*-
"""ai_service onedir 打包配置；产物目录名固定 ai_service，platform 按此路径查找。"""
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
    [],
    exclude_binaries=True,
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
coll = COLLECT(
    exe,
    a.binaries,
    a.datas,
    strip=False,
    upx=False,
    upx_exclude=[],
    name="ai_service",
)
