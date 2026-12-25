# OpenSDR Native Windows Supervisor Launcher
# - Zero "Terminate batch job (Y/N)" on Ctrl+C
# - Automatically restarts websdr.exe when "Restart" is clicked in /admin (exit code 42)
# - Reloads opensdr.conf (or legacy svo888.conf) and swaps websdr_new.exe on every restart

$ErrorActionPreference = "Continue"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$Host.UI.RawUI.WindowTitle = "OpenSDR Native Windows Server"

Set-Location -LiteralPath $PSScriptRoot

function Load-OpenSdrConf {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) { return }
    foreach ($raw in Get-Content -LiteralPath $Path -Encoding UTF8) {
        $line = $raw.Trim()
        if ($line.Length -eq 0 -or $line.StartsWith("#") -or $line.StartsWith(";")) { continue }
        $idx = $line.IndexOf("=")
        if ($idx -lt 1) { continue }
        $key = $line.Substring(0, $idx).Trim()
        $val = $line.Substring($idx + 1)
        $hash = $val.IndexOf("#")
        if ($hash -ge 0) { $val = $val.Substring(0, $hash) }
        $val = $val.Trim()
        if ($key.Length -gt 0) {
            [System.Environment]::SetEnvironmentVariable($key, $val, "Process")
        }
    }
}

$confPath = Join-Path $PSScriptRoot "opensdr.conf"
$legacyConf = Join-Path $PSScriptRoot "svo888.conf"

while ($true) {
    if (Test-Path -LiteralPath ".\websdr_new.exe") {
        Move-Item -LiteralPath ".\websdr_new.exe" -Destination ".\websdr.exe" -Force -ErrorAction SilentlyContinue
    }

    if (Test-Path -LiteralPath $confPath) {
        Load-OpenSdrConf -Path $confPath
    } elseif (Test-Path -LiteralPath $legacyConf) {
        Load-OpenSdrConf -Path $legacyConf
    }

    $port = if ($env:WEBSDR_HARNESS_PORT) { $env:WEBSDR_HARNESS_PORT } else { "8073" }
    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host " OpenSDR Native Windows Server (SDRplay / RTL-SDR / TCP IQ)" -ForegroundColor White
    Write-Host " Web UI:     http://127.0.0.1:$port/" -ForegroundColor Green
    Write-Host " Admin UI:   http://127.0.0.1:$port/admin" -ForegroundColor Green
    Write-Host " Config:     opensdr.conf (reloaded automatically on Restart)" -ForegroundColor Gray
    Write-Host " Source:     $($env:SOFT_IQ_SRC) (CF=$($env:SOFT_IQ_CF) Hz, SR=$($env:SOFT_IQ_SR) Hz, PYR=$($env:SOFT_WF_PYRAMID), WIN=$($env:SOFT_WF_WIN))" -ForegroundColor Yellow
    Write-Host " Stop:       Ctrl+C" -ForegroundColor DarkGray
    Write-Host "============================================================" -ForegroundColor Cyan

    & ".\websdr.exe"
    $code = $LASTEXITCODE

    if ($code -eq 42) {
        Write-Host ""
        Write-Host "[OpenSDR] Admin restart requested - reloading opensdr.conf and restarting in 1s..." -ForegroundColor Cyan
        Start-Sleep -Seconds 1
        continue
    }

    if ($code -eq 0 -or $code -eq -1073741510 -or $code -eq 3221225786) {
        # Clean Ctrl+C / normal stop -> exit immediately without any Y/N prompt
        break
    }

    Write-Host ""
    Write-Host "[OpenSDR] websdr.exe exited with code $code" -ForegroundColor Red
    Write-Host "Press Enter to close..." -ForegroundColor Gray
    [void][Console]::ReadLine()
    break
}
