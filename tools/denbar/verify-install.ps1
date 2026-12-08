<#
.SYNOPSIS
Read-only Denbar package, service and network preflight. Never installs or stops a service.
.DESCRIPTION
Exit 0 means the selected deployment checks passed, not media or 240 Hz qualification.
Dot sourcing loads the inventory evaluator for deterministic tests without running probes.
#>
[CmdletBinding()]
param(
    [string]$InstallRoot,
    [ValidateSet('Preflight', 'Installed')][string]$Mode = 'Preflight',
    [string]$PackageRevision,
    [ValidateRange(1029, 65514)][int]$BasePort = 47989,
    [string]$ConfigBackupPath
)

. (Join-Path $PSScriptRoot 'service-runtime.ps1')

function Test-DenbarObservedFirewall($Inventory,[string]$TargetExecutable) {
    <# .SYNOPSIS Match effective inbound Windows rules to the six streaming ports and loopback management policy. #>
    $expected = Get-DenbarWindowsRuleSpecs @{schemaVersion=2;basePort=[int]$Inventory.basePort}
    $actual = @($Inventory.firewall | Where-Object { $_.program -ieq $TargetExecutable -and $_.enabled -eq 'True' -and $_.direction -eq 'Inbound' })
    if ($actual.Count -ne $expected.Count) { return $false }
    foreach ($spec in $expected) {
        $rule = @($actual | Where-Object { $_.protocol -eq $spec.Protocol -and $_.action -eq $spec.Action -and $_.profile -eq $spec.Profile })
        if ($rule.Count -ne 1) { return $false }
        $ports = @($rule[0].ports | ForEach-Object { [string]$_ } | Sort-Object)
        $remote = @($rule[0].remote | Sort-Object)
        $expectedPorts = @($spec.LocalPort | ForEach-Object { [string]$_ } | Sort-Object)
        if (($ports -join ',') -ne ($expectedPorts -join ',') -or ($remote -join ',') -ne (($spec.RemoteAddress | Sort-Object) -join ',')) { return $false }
    }
    return $true
}

function Test-DenbarInventory {
    <#
    .SYNOPSIS
    Evaluate observed services and listeners without modifying the machine.
    .PARAMETER Inventory
    Observed data including explicit probe errors; unknown ownership fails closed.
    .PARAMETER TargetExecutable
    Absolute expected denbar-stream.exe path.
    .PARAMETER CheckMode
    Preflight rejects any existing service or occupied port; Installed checks ownership.
    #>
    param($Inventory, [string]$TargetExecutable, [string]$CheckMode)
    $problems = [System.Collections.Generic.List[object]]::new()
    foreach ($item in @($Inventory.errors)) { if ($null -ne $item) { $problems.Add($item) } }
    $conflicts = [System.Collections.Generic.List[object]]::new()
    foreach ($service in @($Inventory.services)) {
        if ($CheckMode -eq 'Preflight') {
            $problems.Add(@{ code = 'existingService'; message = 'An existing Sunshine service must be handled before installation.' })
        } elseif ($service.name -ne 'denbar-stream' -or $service.displayName -ne 'denbar-stream' -or $service.account -ne 'LocalSystem' -or $service.startMode -ne 'Auto' -or $service.executable -ine (Join-Path (Split-Path $TargetExecutable) 'tools\sunshinesvc.exe')) {
            $problems.Add(@{ code = 'foreignService'; message = 'Service ownership does not match the target package.' })
        } elseif ($service.state -ne 'Running') {
            $problems.Add(@{ code = 'serviceNotRunning'; message = 'The target service is not running.' })
        }
    }
    if ($CheckMode -eq 'Installed' -and @($Inventory.services).Count -ne 1) {
        $problems.Add(@{ code = 'serviceCount'; message = 'Exactly one target denbar-stream service is required.' })
    }
    foreach ($listener in @($Inventory.listeners)) {
        if ($CheckMode -eq 'Preflight' -or [string]::IsNullOrEmpty($listener.executable) -or $listener.executable -ine $TargetExecutable) {
            $conflicts.Add($listener)
        }
    }
    if ($conflicts.Count -gt 0) {
        $problems.Add(@{ code = 'portConflict'; message = 'A required port is occupied or its owner cannot be verified.' })
    }
    if ($CheckMode -eq 'Installed') {
        if (-not (Test-DenbarObservedFirewall $Inventory $TargetExecutable)) {
            $problems.Add(@{ code = 'firewallPolicy'; message = 'Expected routed media allows and remote management block were not verified.' })
        }
        $owned = @($Inventory.listeners | Where-Object { $_.executable -ieq $TargetExecutable })
        $owners = @($owned | ForEach-Object { $_.processId } | Sort-Object -Unique)
        if ($owners.Count -gt 1) {
            $problems.Add(@{ code = 'multipleServerProcesses'; message = 'Required ports belong to more than one server process.' })
        }
        $serviceIds = @($Inventory.services | Where-Object { $_.name -eq 'denbar-stream' } | ForEach-Object { $_.processId })
        foreach ($listener in $owned) {
            if (-not $listener.processId -or -not $listener.parentProcessId -or $listener.parentProcessId -notin $serviceIds) {
                $problems.Add(@{ code = 'serviceProcessMismatch'; message = 'The listener is not a verified child of the target service.' })
                break
            }
        }
        foreach ($port in @($Inventory.requiredTcpPorts)) {
            $owned = @($Inventory.listeners | Where-Object { $_.protocol -eq 'TCP' -and $_.port -eq $port -and $_.executable -ieq $TargetExecutable })
            if ($owned.Count -eq 0) {
                $problems.Add(@{ code = 'missingListener'; message = "Target TCP listener $port is missing." })
            }
        }
    }
    return @{ errors = @($problems.ToArray()); conflicts = @($conflicts.ToArray()) }
}

function Get-DenbarServiceExecutable {
    <# .SYNOPSIS Extract the executable from a quoted or unquoted service image path. #>
    param([string]$ImagePath)
    if ($ImagePath -match '^\s*"([^"]+\.exe)"(?:\s|$)') { return [IO.Path]::GetFullPath($matches[1]) }
    if ($ImagePath -match '^\s*(\S+\.exe)(?:\s|$)') { return [IO.Path]::GetFullPath($matches[1]) }
    return $null
}

function Get-DenbarBackupEvidence {
    <# .SYNOPSIS Read backup file hashes and permissions without changing the backup. #>
    param([string]$Backup)
    $backupRoot = Get-Item -LiteralPath $Backup -ErrorAction Stop
    if (-not $backupRoot.PSIsContainer) { throw 'Backup must be a directory.' }
    $items = [System.Collections.Generic.List[object]]::new()
    $pending = [System.Collections.Generic.Queue[object]]::new()
    $pending.Enqueue($backupRoot)
    while ($pending.Count -gt 0) {
        $item = $pending.Dequeue()
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Backup reparse points require an explicit separate backup; traversal refused.' }
        $items.Add($item)
        $acl = Get-Acl -LiteralPath $item.FullName -ErrorAction Stop
        foreach ($access in $acl.Access) {
            $sid = $access.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value
            if ($access.AccessControlType -eq 'Allow' -and $sid -in @('S-1-1-0', 'S-1-5-11', 'S-1-5-32-545')) {
                throw 'Backup permits broad access; restrict it before deployment.'
            }
        }
        if ($item.PSIsContainer) {
            foreach ($child in @(Get-ChildItem -LiteralPath $item.FullName -Force -ErrorAction Stop)) { $pending.Enqueue($child) }
        }
    }
    $files = @($items | Where-Object { -not $_.PSIsContainer })
    if ($files.Count -eq 0) { throw 'Backup is empty.' }
    return @{ path = $backupRoot.FullName; files = @($files | ForEach-Object { @{ name = $_.FullName.Substring($backupRoot.FullName.Length + 1); sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256 -ErrorAction Stop).Hash.ToLowerInvariant() } }) }
}

function Invoke-DenbarInstallVerification {
    <# .SYNOPSIS Collect local evidence and return a JSON-compatible deployment report. #>
    param([string]$Root, [string]$Revision, [string]$CheckMode, [int]$Port, [string]$Backup)
    $errorsFound = [System.Collections.Generic.List[object]]::new()
    $services = @()
    $listeners = [System.Collections.Generic.List[object]]::new()
    $drivers = $null
    $firewall = $null
    $backupInfo = $null
    $binaryHash = $null
    $target = Join-Path ([IO.Path]::GetFullPath($Root)) 'denbar-stream.exe'
    $tcpPorts = @(($Port - 5), $Port, ($Port + 1), ($Port + 21))
    $udpPorts = @(($Port + 9), ($Port + 10), ($Port + 11))
    try {
        if ($Revision -notmatch '^[0-9a-fA-F]{40}$') { throw 'A full source commit is required.' }
        $binaryHash = (Get-FileHash -LiteralPath $target -Algorithm SHA256 -ErrorAction Stop).Hash.ToLowerInvariant()
    } catch { $errorsFound.Add(@{ code = 'packageEvidence'; message = $_.Exception.Message }) }
    try {
        $services = @(Get-CimInstance Win32_Service -Filter "Name='denbar-stream' OR Name='SunshineService' OR Name='sunshinesvc'" -ErrorAction Stop | ForEach-Object {
            @{ name = $_.Name; displayName = $_.DisplayName; account = $_.StartName; state = $_.State; startMode = $_.StartMode; executable = Get-DenbarServiceExecutable $_.PathName; processId = $_.ProcessId }
        })
    } catch { $errorsFound.Add(@{ code = 'serviceProbe'; message = 'Service inventory could not be read.' }) }
    try {
        $tcp = @(Get-NetTCPConnection -State Listen -ErrorAction Stop | Where-Object { $_.LocalPort -in $tcpPorts })
        $udp = @(Get-NetUDPEndpoint -ErrorAction Stop | Where-Object { $_.LocalPort -in $udpPorts })
        foreach ($entry in @($tcp) + @($udp)) {
            $executable = $null
            $parentProcessId = $null
            try {
                $process = Get-CimInstance Win32_Process -Filter "ProcessId=$($entry.OwningProcess)" -ErrorAction Stop
                $executable = $process.ExecutablePath
                $parentProcessId = $process.ParentProcessId
            } catch { }
            $listeners.Add(@{ protocol = $(if ($entry -in $tcp) { 'TCP' } else { 'UDP' }); address = $entry.LocalAddress; port = $entry.LocalPort; processId = $entry.OwningProcess; parentProcessId = $parentProcessId; executable = $executable })
        }
    } catch { $errorsFound.Add(@{ code = 'networkProbe'; message = 'Complete TCP and UDP inventory could not be read.' }) }
    try {
        $drivers = @{
            broker = @(Get-CimInstance Win32_Service -Filter "Name='libvirtualhid_broker'" -ErrorAction Stop | Select-Object Name, State)
            devices = @(Get-CimInstance Win32_PnPSignedDriver -ErrorAction Stop | Where-Object { $_.DeviceID -like 'ROOT\LIBVIRTUALHID*' -or $_.DeviceName -match 'ViGEm|Virtual HID' } | Select-Object DeviceName, DeviceID, DriverVersion)
            verifiedInput = $false
        }
    } catch { $errorsFound.Add(@{ code = 'driverProbe'; message = 'Input driver inventory is unknown.' }) }
    try {
        $firewall = @(Get-NetFirewallRule -PolicyStore ActiveStore -ErrorAction Stop | Where-Object { $_.Name -like 'Denbar-*-TCP' -or $_.Name -like 'Denbar-*-UDP' -or $_.Name -like 'Denbar-*-Management' -or $_.DisplayName -in @('denbar-stream','Sunshine') } | ForEach-Object {
            $rule = $_
            Get-NetFirewallApplicationFilter -AssociatedNetFirewallRule $rule -ErrorAction Stop | ForEach-Object {
                $ports = Get-NetFirewallPortFilter -AssociatedNetFirewallRule $rule -ErrorAction Stop
                $addresses = Get-NetFirewallAddressFilter -AssociatedNetFirewallRule $rule -ErrorAction Stop
                @{ program=$_.Program; enabled=[string]$rule.Enabled; direction=[string]$rule.Direction; action=[string]$rule.Action; profile=[string]$rule.Profile;
                   protocol=[string]$ports.Protocol; ports=@($ports.LocalPort); remote=@($addresses.RemoteAddress) }
            }
        })
    } catch { $errorsFound.Add(@{ code = 'firewallProbe'; message = 'Firewall program ownership is unknown.' }) }
    if ($Backup) {
        try {
            $backupInfo = Get-DenbarBackupEvidence $Backup
        } catch { $errorsFound.Add(@{ code = 'backupEvidence'; message = $_.Exception.Message }) }
    }
    $inventory = @{ services = $services; firewall = $firewall; basePort = $Port; listeners = @($listeners.ToArray()); requiredTcpPorts = $tcpPorts; errors = @($errorsFound.ToArray()) }
    $evaluation = Test-DenbarInventory $inventory $target $CheckMode
    return [ordered]@{
        schemaVersion = 1; mode = $CheckMode; packageRevision = $Revision; binarySha256 = $binaryHash
        serviceStatus = $services; portConflict = $evaluation.conflicts; inputDriverStatus = $drivers
        firewall = $firewall; configBackupPath = $Backup; backupEvidence = $backupInfo
        errors = $evaluation.errors; passed = ($evaluation.errors.Count -eq 0); mediaQualified = $false
    }
}

if ($MyInvocation.InvocationName -ne '.') {
    try {
        if (-not $InstallRoot) { throw 'InstallRoot is required.' }
        $report = Invoke-DenbarInstallVerification $InstallRoot $PackageRevision $Mode $BasePort $ConfigBackupPath
        $report | ConvertTo-Json -Depth 12
        if (-not $report.passed) { exit 1 }
        exit 0
    } catch {
        @{ schemaVersion = 1; packageRevision = $PackageRevision; serviceStatus = $null; portConflict = $null; inputDriverStatus = $null; configBackupPath = $ConfigBackupPath; passed = $false; errors = @(@{ code = 'verificationFailed'; message = $_.Exception.Message }) } | ConvertTo-Json -Depth 6
        exit 1
    }
}
