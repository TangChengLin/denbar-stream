@echo off
setlocal
set "port=%~1"
if not defined port set "port=47989"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%~dp0set-firewall-rules.ps1" -Action Install -Port "%port%"
exit /b %ERRORLEVEL%
