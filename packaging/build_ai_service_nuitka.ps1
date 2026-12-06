param(
    [string]$Python = (Join-Path $PSScriptRoot "..\.venv\Scripts\python.exe"),
    [string]$BuildDir = (Join-Path $PSScriptRoot "..\build"),
    [string]$OutputDir = "",
    [ValidateSet("auto", "msvc", "mingw64")]
    [string]$Compiler = "auto"
)

$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not (Test-Path $Python)) { throw "Python not found: $Python" }
$python = (Resolve-Path $Python).Path
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
if ([string]::IsNullOrWhiteSpace($OutputDir)) { $OutputDir = Join-Path $BuildDir "ai_service" }
$OutputDir = [IO.Path]::GetFullPath($OutputDir)
$work = Join-Path $BuildDir "nuitka"

if (Test-Path $OutputDir) { Remove-Item -LiteralPath $OutputDir -Recurse -Force }
if (Test-Path $work) { Remove-Item -LiteralPath $work -Recurse -Force }
New-Item -ItemType Directory -Force -Path $work | Out-Null

$arguments = @(
    "-m", "nuitka",
    "--standalone",
    "--assume-yes-for-downloads",
    "--remove-output",
    "--output-dir=$work",
    "--output-filename=ai_service.exe",
    "--include-data-dir=$root\src\ai_service\resources=ai_service/resources",
    "--include-package=ai_service",
    "--include-package=uvicorn",
    "--include-package=openai",
    "--include-package=websockets",
    "--include-package=anyio",
    "--include-package=fastapi",
    "--include-package=starlette",
    "--include-package=pydantic",
    "--nofollow-import-to=ai_service.tests",
    "--nofollow-import-to=ai_service.tools",
    "--nofollow-import-to=openai.helpers",
    (Join-Path $root "packaging\entry.py")
)
if ($Compiler -eq "msvc") { $arguments += "--msvc=latest" }
if ($Compiler -eq "mingw64") { $arguments += "--mingw64" }

& $python @arguments
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$built = Get-ChildItem -LiteralPath $work -Directory -Filter "*.dist" | Select-Object -First 1
if ($null -eq $built) { throw "Nuitka standalone output not found under $work" }
Move-Item -LiteralPath $built.FullName -Destination $OutputDir
Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue

$exe = Join-Path $OutputDir "ai_service.exe"
if (-not (Test-Path $exe)) { throw "Nuitka output missing: $exe" }
Write-Host "Packaged (Nuitka): $exe"
