@echo off
setlocal
for %%I in ("%~dp0\..") do set "DENBAR_SETUP_ROOT=%%~fI"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $root=$env:DENBAR_SETUP_ROOT; . (Join-Path $root 'tools/denbar/service-core.ps1'); . (Join-Path $root 'tools/denbar/service-runtime.ps1'); . (Join-Path $root 'scripts/sunshine-setup-process.ps1'); Test-DenbarWindowsAncestors $root; Initialize-DenbarInstallerImage $root | Out-Null"
exit /b %ERRORLEVEL%
