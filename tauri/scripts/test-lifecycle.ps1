#requires -Version 7.0
# Uses only copies of the no-bundle debug build and isolated mock data.
$ErrorActionPreference = 'Stop'
if (-not $IsWindows) { throw 'This test needs a Windows desktop.' }
if (Get-Process -Name lingban -ErrorAction SilentlyContinue) {
    throw 'Close Lingban before running the lifecycle tests.'
}

$debugDir = (Resolve-Path -LiteralPath "$PSScriptRoot\..\src-tauri\target\debug").Path
$build = [IO.Path]::GetFullPath("$PSScriptRoot\..\..\build")
$run = Join-Path $build ("lifecycle-" + [guid]::NewGuid().ToString('N'))
$exe = Join-Path $run 'lingban.exe'
$service = Join-Path $run 'ai_service.exe'
$null = New-Item -ItemType Directory -Path $run

function Start-TestClient {
    $info = [Diagnostics.ProcessStartInfo]::new($exe)
    $info.WorkingDirectory = $run
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.Environment['LOCALAPPDATA'] = $run
    $info.Environment['WEBVIEW2_USER_DATA_FOLDER'] = Join-Path $run 'webview'
    $info.Environment['TEMP'] = $run
    $info.Environment['TMP'] = $run
    return [Diagnostics.Process]::Start($info)
}

function Wait-TestCondition([scriptblock]$Condition, [string]$Description, [int]$Seconds = 25) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        if (& $Condition) { return }
        Start-Sleep -Milliseconds 100
    } while ($timer.Elapsed.TotalSeconds -lt $Seconds)
    throw "Timeout waiting for $Description"
}

function Get-TestService {
    Get-Process -Name ai_service -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $service }
}

function Wait-TestReady {
    $script:port = 0
    Wait-TestCondition {
        $process = Get-CimInstance Win32_Process -Filter "Name='ai_service.exe'" |
            Where-Object { $_.ExecutablePath -eq $service } | Select-Object -First 1
        if ($process.CommandLine -match '--mock' -and $process.CommandLine -match '--port (\d+)') {
            $script:port = [int]$Matches[1]
            try {
                $response = Invoke-RestMethod "http://127.0.0.1:$port/health" -NoProxy -TimeoutSec 1
                Write-Host "GET /health $port $($response.status)"
                return $response.status -eq 'ok'
            } catch { return $false }
        }
        return $false
    } 'mock service readiness'
}

function Close-TestClient($Client) {
    Wait-TestCondition { $Client.Refresh(); $Client.MainWindowHandle -ne 0 } 'pet window'
    if (-not $Client.CloseMainWindow()) { throw 'Closing pet window failed' }
    if (-not $Client.WaitForExit(7500) -or $Client.ExitCode -ne 0) { throw 'Client exit failed' }
    Wait-TestCondition { -not (Get-TestService) } 'all sidecar processes to exit' 3
}

try {
    Copy-Item -LiteralPath "$debugDir\lingban.exe" -Destination $exe
    Copy-Item -LiteralPath "$debugDir\ai_service.exe" -Destination $service

    $app = Start-TestClient
    Wait-TestReady
    Close-TestClient $app
    Write-Host 'PASS healthy service and normal window close'

    $app = Start-TestClient
    Wait-TestCondition { Get-TestService } 'sidecar launch'
    Close-TestClient $app
    Write-Host 'PASS close during startup'

    $app = Start-TestClient
    Wait-TestReady
    $app.Kill()
    Wait-TestCondition { -not (Get-TestService) } 'Job Object cleanup after crash' 5
    Write-Host 'PASS unexpected client exit'
} catch {
    Write-Warning $_.Exception.Message
    throw
} finally {
    Get-Process -Name lingban,ai_service -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -in @($exe, $service) } | Stop-Process -Force -ErrorAction SilentlyContinue
    # WebView2 may still be closing its profile after the last window is gone.
    Wait-TestCondition {
        if (-not (Test-Path -LiteralPath $run)) { return $true }
        $actual = (Resolve-Path -LiteralPath $run).Path
        if ((Split-Path -Parent $actual) -ne $build -or $actual -ne $run -or
            (Get-Item -LiteralPath $actual).LinkType) { throw 'Unexpected test directory' }
        Remove-Item -LiteralPath $actual -Recurse -Force -ErrorAction SilentlyContinue
        return -not (Test-Path -LiteralPath $actual)
    } 'temporary test data cleanup' 30
}
