@echo off
setlocal
title CornerScope - Optional NVIDIA counters
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -File "%~dp0tools\Get-NvidiaCounters.ps1"
set "rc=%ERRORLEVEL%"
echo.
if not "%rc%"=="0" echo Setup did not finish. See the NVIDIA section in the guide.
pause
exit /b %rc%
