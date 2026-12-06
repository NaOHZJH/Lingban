param(
    [string]$Python = (Join-Path $PSScriptRoot "..\.venv\Scripts\python.exe"),
    [string]$BuildDir = (Join-Path $PSScriptRoot "..\build"),
    [string]$OutputDir = ""
)

$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not (Test-Path $Python)) { throw "Python not found: $Python" }
$python = (Resolve-Path $Python).Path
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
if ([string]::IsNullOrWhiteSpace($OutputDir)) { $OutputDir = Join-Path $BuildDir "ai_service" }
$OutputDir = [IO.Path]::GetFullPath($OutputDir)

if (Test-Path $OutputDir) { Remove-Item -LiteralPath $OutputDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

& $python -m PyInstaller --noconfirm --clean --log-level WARN `
    --distpath $BuildDir `
    --workpath (Join-Path $BuildDir "pyinstaller") `
    (Join-Path $root "packaging\ai_service.spec")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$built = Join-Path $BuildDir "ai_service"
if (-not (Test-Path (Join-Path $built "ai_service.exe"))) {
    throw "PyInstaller output missing: $built"
}
if ($built -ne $OutputDir) {
    Move-Item -LiteralPath $built -Destination $OutputDir
}
Write-Host "Packaged (PyInstaller): $(Join-Path $OutputDir 'ai_service.exe')"
