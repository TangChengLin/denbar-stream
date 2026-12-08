@echo off
setlocal DisableDelayedExpansion
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\denbar\service.ps1" -Action Uninstall %*
set "DENBAR_RESULT=%ERRORLEVEL%"
if not "%DENBAR_NO_PAUSE%"=="1" pause
exit /b %DENBAR_RESULT%
