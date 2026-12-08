<# .SYNOPSIS Control the native installer's own automatic streaming service through the common SCM backend. #>
param([ValidateSet('Install','Remove','Verify','RollbackFresh','RollbackUpgrade')][string]$Action)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
. (Join-Path $root 'tools/denbar/service-core.ps1')
. (Join-Path $root 'tools/denbar/service-runtime.ps1')
Test-DenbarWindowsAncestors $root
$config = Join-Path $root 'config'
$state = @{schemaVersion=2; wrapper=(Join-Path $root 'tools\sunshinesvc.exe'); installRoot=$root; configRoot=$config}
if ($Action -eq 'Verify') { Assert-DenbarWindowsService $state | Out-Null; return }
$existing = Assert-DenbarWindowsService $state $true
$backend = New-DenbarWindowsBackend @($state)
if ($Action -in @('Remove','RollbackFresh','RollbackUpgrade')) {
    if ($existing) {
        if ($existing.State -ne 'Stopped') { & $backend.Stop $state }
        if ($Action -ne 'RollbackUpgrade') { & $backend.Remove $state }
    }
    if ($Action -eq 'RollbackFresh') {
        & (Join-Path $PSScriptRoot 'set-firewall-rules.ps1') -Action Remove
    }
    return
}
if (!(Test-Path -LiteralPath $state.wrapper -PathType Leaf) -or !(Test-Path -LiteralPath (Join-Path $root 'denbar-stream.exe') -PathType Leaf)) {
    throw 'The service wrapper and media executable must both be installed.'
}
$state.basePort = (Get-DenbarConfiguration $config -Preview).port
try {
    & $backend.Configure $state
    & $backend.Start $state
    & $backend.Wait $state
} catch {
    # MSI may roll back the executable payload on failure. A fresh registration
    # cannot outlive that payload. An upgrade keeps its existing registration.
    $candidate = Assert-DenbarWindowsService $state $true
    if ($candidate) {
        if ($candidate.State -ne 'Stopped') { & $backend.Stop $state }
        if (!$existing) { & $backend.Remove $state }
    }
    throw
}
