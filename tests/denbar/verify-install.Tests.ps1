<# .SYNOPSIS Deterministic deployment conflict regressions; never changes services or firewall rules. #>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\tools\denbar\verify-install.ps1')
$checks = 0
function Assert-Check {
    <# .SYNOPSIS Fail the test process when the asserted deployment invariant is false. #>
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw $Message }
    $script:checks++
}
$target = 'C:\DenbarTest\denbar-stream.exe'
$empty = @{ services = @(); listeners = @(); requiredTcpPorts = @(47984, 47989, 47990, 48010); errors = @() }
$result = Test-DenbarInventory $empty $target 'Preflight'
Assert-Check ($result.errors.Count -eq 0) 'Unused host must pass preflight.'
$result = Test-DenbarInventory $empty $target 'Installed'
Assert-Check ($result.errors.Count -eq 6) 'Absent firewall, service and four absent listeners must fail installed checks.'
$ready = @{
    services = @(@{ name = 'denbar-stream'; displayName = 'denbar-stream'; account = 'LocalSystem'; startMode = 'Auto'; state = 'Running'; executable = 'C:\DenbarTest\tools\sunshinesvc.exe'; processId = 40 })
    listeners = @($empty.requiredTcpPorts | ForEach-Object { @{ protocol = 'TCP'; port = $_; executable = $target; address = '::'; processId = 41; parentProcessId = 40 } })
    requiredTcpPorts = $empty.requiredTcpPorts; errors = @()
}
$ready.firewall = @(
    @{program=$target;enabled='True';profile='Any';direction='Inbound';action='Allow';protocol='TCP';ports=@('47984','47989','48010');remote=@('Any')},
    @{program=$target;enabled='True';profile='Any';direction='Inbound';action='Allow';protocol='UDP';ports=@('47998','47999','48000');remote=@('Any')},
    @{program=$target;enabled='True';profile='Any';direction='Inbound';action='Block';protocol='TCP';ports=@('47990');remote=@('0.0.0.0-126.255.255.255','128.0.0.0-255.255.255.255','::2-ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff')}
)
$ready.basePort = 47989
Assert-Check ((Test-DenbarInventory $ready $target 'Installed').errors.Count -eq 0) 'Owned IPv6 listeners and running service must pass.'
Assert-Check ((Test-DenbarInventory $ready $target 'Preflight').errors.Count -eq 2) 'Repeat installation must detect existing service and occupied ports.'
$ready.services[0].executable = 'C:\Other\tools\sunshinesvc.exe'
Assert-Check ((Test-DenbarInventory $ready $target 'Installed').errors.code -contains 'foreignService') 'Same service name with foreign path must fail.'
$ready.services[0].executable = 'C:\DenbarTest\tools\sunshinesvc.exe'
$ready.services[0].state = 'Stopped'
Assert-Check ((Test-DenbarInventory $ready $target 'Installed').errors.code -contains 'serviceNotRunning') 'Stopped service must fail.'
$ready.services[0].state = 'Running'
$ready.listeners[0].executable = $null
$result = Test-DenbarInventory $ready $target 'Installed'
Assert-Check ($result.errors.code -contains 'portConflict') 'Unknown process ownership must fail.'
Assert-Check ($result.errors.code -contains 'missingListener') 'Unknown owner cannot satisfy target readiness.'
$ready.listeners[0].executable = 'C:\Other\denbar-stream.exe'
Assert-Check ((Test-DenbarInventory $ready $target 'Installed').conflicts.Count -eq 1) 'Same executable basename in another folder must conflict.'
$empty.errors = @(@{ code = 'networkProbe'; message = 'unknown' })
Assert-Check ((Test-DenbarInventory $empty $target 'Preflight').errors.Count -eq 1) 'Probe failure cannot become an empty successful inventory.'
Assert-Check ((Get-DenbarServiceExecutable '"C:\Program Files\Denbar\tools\sunshinesvc.exe" --arg') -eq 'C:\Program Files\Denbar\tools\sunshinesvc.exe') 'Quoted service path must parse without its arguments.'
Assert-Check ($null -eq (Get-DenbarServiceExecutable 'C:\Program Files\Denbar\tools\sunshinesvc.exe')) 'Ambiguous unquoted service path must remain unknown.'
Assert-Check ((Get-DenbarServiceExecutable 'C:\DenbarTest\tools\sunshinesvc.exe') -eq 'C:\DenbarTest\tools\sunshinesvc.exe') 'Unquoted path without spaces must parse.'
$ready.services[0].processId = 40
foreach ($listener in $ready.listeners) {
    $listener.executable = $target
    $listener.processId = 41
    $listener.parentProcessId = 40
}
Assert-Check ((Test-DenbarInventory $ready $target 'Installed').errors.Count -eq 0) 'One service-owned process must pass.'
$ready.listeners[0].parentProcessId = 99
Assert-Check ((Test-DenbarInventory $ready $target 'Installed').errors.code -contains 'serviceProcessMismatch') 'A same-path foreground process cannot impersonate the service child.'
$ready.listeners[0].parentProcessId = 40
$ready.listeners[0].processId = 42
Assert-Check ((Test-DenbarInventory $ready $target 'Installed').errors.code -contains 'multipleServerProcesses') 'Multiple same-path processes cannot jointly satisfy readiness.'
$ready.listeners[0].processId = 41
$ready.firewall[0].remote = @('LocalSubnet')
Assert-Check ((Test-DenbarInventory $ready $target 'Installed').errors.code -contains 'firewallPolicy') 'Private-subnet-only media cannot satisfy the routed streaming policy.'
$ready.firewall[0].remote = @('Any')
$ready.firewall[0].ports += '47990'
Assert-Check ((Test-DenbarInventory $ready $target 'Installed').errors.code -contains 'firewallPolicy') 'An allow rule containing the management port must fail.'
$ready.firewall[0].ports = @('47984','47989','48010')
$ready.firewall[2].enabled = 'False'
Assert-Check ((Test-DenbarInventory $ready $target 'Installed').errors.code -contains 'firewallPolicy') 'A disabled management block must fail.'
Write-Output "Deployment regression checks passed: $checks"
