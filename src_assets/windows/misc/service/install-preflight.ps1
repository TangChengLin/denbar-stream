<# .SYNOPSIS Check the target and SCM ownership before native installer files are replaced. #>
param([Parameter(Mandatory=$true)][string]$InstallRoot,[switch]$HelpersLoaded,[switch]$AllowRunning)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath($InstallRoot).TrimEnd('\')
if (!$HelpersLoaded) {
    $helpers = if (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'service-core.ps1')) {
        $PSScriptRoot # NSIS extracts its trusted helpers to its private plugin directory.
    } else { Join-Path (Split-Path $PSScriptRoot) 'tools/denbar' }
    . (Join-Path $helpers 'service-core.ps1')
    . (Join-Path $helpers 'service-runtime.ps1')
}
if (!(Test-DenbarWithin $root ([Environment]::GetFolderPath('ProgramFiles')))) { throw 'Install denbar-stream below Program Files.' }
Test-DenbarWindowsAncestors $root
if (Test-Path -LiteralPath $root) { Test-DenbarWindowsProtection $root $false }
$expected = '"' + (Join-Path $root 'tools\sunshinesvc.exe') + '"'
foreach ($service in @(Get-DenbarWindowsServiceRegistration)) {
    if ($service.Name -ne 'denbar-stream' -or $service.DisplayName -ne 'denbar-stream' -or $service.PathName -ine $expected -or $service.StartName -ne 'LocalSystem') {
        throw 'Migrate the existing streaming service before installing this package. Its registration and files have been retained.'
    }
    if (!$AllowRunning -and $service.State -ne 'Stopped') { throw 'Drain the host and stop denbar-stream before replacing the streaming package.' }
}
