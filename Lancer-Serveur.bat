@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\launch_online.ps1" -Mode Server %*
set "result=%errorlevel%"
if not "%result%"=="0" pause
exit /b %result%
