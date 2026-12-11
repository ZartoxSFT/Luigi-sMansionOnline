@echo off
setlocal
if "%~1"=="" (
    start "" powershell.exe -NoProfile -STA -WindowStyle Hidden -ExecutionPolicy Bypass -File "%~dp0tools\online_launcher.ps1"
    exit /b
)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\launch_online.ps1" %*
set "result=%errorlevel%"
if not "%result%"=="0" pause
exit /b %result%
