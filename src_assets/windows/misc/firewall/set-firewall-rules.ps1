<# .SYNOPSIS Configure the native package's program-scoped media and local management rules. #>
param([ValidateSet('Install','Remove')][string]$Action='Install',[ValidateRange(1029,65514)][int]$Port=47989)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
. (Join-Path $root 'tools/denbar/service-core.ps1')
. (Join-Path $root 'tools/denbar/service-runtime.ps1')
Test-DenbarWindowsAncestors $root
$state = @{schemaVersion=2; installRoot=$root; basePort=$Port; rules=@('Denbar-Installer-TCP','Denbar-Installer-UDP','Denbar-Installer-Management')}
Set-DenbarWindowsRules $state ($Action -eq 'Remove') $true
