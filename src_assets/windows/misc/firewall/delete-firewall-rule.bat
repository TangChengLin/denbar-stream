@echo off
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%~dp0set-firewall-rules.ps1" -Action Remove
exit /b %ERRORLEVEL%
