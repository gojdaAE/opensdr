@echo off
start "" powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0run_opensdr.ps1" %*
exit /b 0
