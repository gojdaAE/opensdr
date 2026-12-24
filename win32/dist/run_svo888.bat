@echo off
start "" powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0run_svo888.ps1" %*
exit /b 0
