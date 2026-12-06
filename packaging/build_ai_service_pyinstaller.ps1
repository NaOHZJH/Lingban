param(
    [string]$Python = (Join-Path $PSScriptRoot "..\.venv\Scripts\python.exe"),
    [string]$BuildDir = (Join-Path $PSScriptRoot "..\build"),
    [string]$OutputFile = ""
)

$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not (Test-Path $Python)) { throw "Python not found: $Python" }
$python = (Resolve-Path $Python).Path
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
if ([string]::IsNullOrWhiteSpace($OutputFile)) { $OutputFile = Join-Path $BuildDir "ai_service.exe" }
$OutputFile = [IO.Path]::GetFullPath($OutputFile)

# 依赖只在 .venv 内下载安装: 用同一解释器的 pip, 不碰系统 Python
& $python -c "import PyInstaller, fastapi, uvicorn, openai, websockets" 2>$null
if ($LASTEXITCODE -ne 0) {
    & $python -m pip install --disable-pip-version-check -e "$($root)[packaging]"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

if (Test-Path $OutputFile) { Remove-Item -LiteralPath $OutputFile -Force }
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

& $python -m PyInstaller --noconfirm --clean --log-level WARN `
    --distpath $BuildDir `
    --workpath (Join-Path $BuildDir "pyinstaller") `
    (Join-Path $root "packaging\ai_service.spec")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$built = Join-Path $BuildDir "ai_service.exe"
if (-not (Test-Path $built)) { throw "PyInstaller output missing: $built" }
if ($built -ne $OutputFile) {
    Move-Item -LiteralPath $built -Destination $OutputFile -Force
}
Write-Host "Packaged (PyInstaller, onefile): $OutputFile"
