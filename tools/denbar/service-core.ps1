<# .SYNOPSIS File contracts and recoverable deployment transactions; no SCM or firewall calls. #>
$denbarModules = [IO.Path]::Combine($PSHOME,'Modules')
$env:PSModulePath = $denbarModules + ';' + $env:PSModulePath
Import-Module ([IO.Path]::Combine($denbarModules,'Microsoft.PowerShell.Utility','Microsoft.PowerShell.Utility.psd1'))

. (Join-Path $PSScriptRoot 'service-image.ps1')
. (Join-Path $PSScriptRoot 'service-credentials.ps1')

function Get-DenbarSha256([string]$Path) {
    # WinPS Get-FileHash imports an internal WhatIf-sensitive ProviderPath pipeline.
    # Use a read-only stream so real script-level -WhatIf still validates bytes.
    $stream=[IO.File]::OpenRead($Path);$algorithm=[Security.Cryptography.SHA256]::Create()
    try{return [BitConverter]::ToString($algorithm.ComputeHash($stream)).Replace('-','').ToLowerInvariant()}
    finally{$algorithm.Dispose();$stream.Dispose()}
}

function Get-DenbarPath([string]$Path) {
    if ([string]::IsNullOrWhiteSpace($Path) -or $Path.StartsWith('\\')) { throw 'A local absolute directory is required.' }
    if (-not [IO.Path]::IsPathRooted($Path)) { throw 'Relative deployment directories are not allowed.' }
    $full = [IO.Path]::GetFullPath($Path).TrimEnd('\','/')
    if ($full.Length -le [IO.Path]::GetPathRoot($full).Length) { throw 'A drive root cannot be a deployment directory.' }
    $probe = $full
    while ($probe) {
        if (Test-Path -LiteralPath $probe) {
            $attributes = (Get-Item -LiteralPath $probe -Force).Attributes
            if ($attributes -band ([IO.FileAttributes]::ReparsePoint -bor [IO.FileAttributes]::Encrypted)) { throw ('Reparse/encrypted path is unsupported: ' + $probe) }
        }
        $parent = [IO.Path]::GetDirectoryName($probe)
        if ($parent -eq $probe) { break }; $probe = $parent
    }
    return $full
}
function Test-DenbarWithin([string]$Child,[string]$Parent) {
    return $Child.StartsWith(($Parent.TrimEnd('\') + '\'),[StringComparison]::OrdinalIgnoreCase)
}
function Read-DenbarJson([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    if ((Get-Item -LiteralPath $Path).Length -gt 8388608) { throw 'Deployment metadata exceeds its size limit.' }
    return [IO.File]::ReadAllText($Path) | ConvertFrom-Json
}
function Write-DenbarJson($Value,[string]$Path,$Backend) {
    $temporary = $Path + '.' + [guid]::NewGuid().ToString('N') + '.tmp'
    [IO.File]::WriteAllText($temporary,($Value | ConvertTo-Json -Depth 24),[Text.UTF8Encoding]::new($false))
    & $Backend.Protect $temporary $true
    if (Test-Path -LiteralPath $Path) { [IO.File]::Replace($temporary,$Path,[NullString]::Value) } else { [IO.File]::Move($temporary,$Path) }
    & $Backend.Protect $Path $true
}
function Get-DenbarFiles([string]$Root,[switch]$SkipConfig,[switch]$MetadataOnly) {
    if (-not $Root -or -not (Test-Path -LiteralPath $Root)) { return @() }
    $Root = Get-DenbarPath $Root
    $pending=[Collections.Generic.Queue[string]]::new();$pending.Enqueue($Root)
    @(while($pending.Count){
        foreach($item in @(Get-ChildItem -LiteralPath $pending.Dequeue() -Force)){
            $relative=$item.FullName.Substring($Root.Length+1).Replace('\','/')
            if($SkipConfig -and ($relative -eq 'config' -or $relative -like 'config/*')){continue}
            if($item.Attributes -band ([IO.FileAttributes]::ReparsePoint -bor [IO.FileAttributes]::Encrypted)){throw 'Reparse/encrypted files are unsupported.'}
            if($item.PSIsContainer){$pending.Enqueue($item.FullName)}else{
                $hash=if($MetadataOnly){$null}else{Get-DenbarSha256 $item.FullName}
                [pscustomobject]@{path=$relative;size=$item.Length;sha256=$hash}
            }
        }
    })
}
function Assert-DenbarFiles($Files,[string]$Root) {
    foreach ($file in $Files) {
        $path = [IO.Path]::GetFullPath((Join-Path $Root $file.path))
        if (-not (Test-DenbarWithin $path $Root)) { throw 'File escaped its deployment directory.' }
        if (-not (Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path -Force).Length -ne $file.size -or
            (Get-DenbarSha256 $path) -cne $file.sha256.ToLowerInvariant()) { throw ('Package/configuration file differs: ' + $file.path) }
    }
}
# Deployment record version 1 belongs to the original Denbar SYSTEM service.
# Use these fixed identities for both forward migration and interrupted rollback.
function Get-DenbarServiceIdentity($State) {
    switch ($State.schemaVersion) {
        1 { return @{name='SunshineService';display='Denbar Sunshine Service';media='sunshine.exe';mode='Manual'} }
        2 { return @{name='denbar-stream';display='denbar-stream';media='denbar-stream.exe';mode='Auto'} }
        default { throw 'Unsupported managed deployment record.' }
    }
}

function Get-DenbarPackage([string]$Root,[int]$DeploymentVersion=2) {
    $Root = Get-DenbarPath $Root
    $manifestPath = Join-Path $Root 'denbar-package.json'
    $manifest = Read-DenbarJson $manifestPath
    if (-not $manifest -or $manifest.schemaVersion -ne 1 -or $manifest.build.sourceCommit -notmatch '^[0-9a-fA-F]{40}$' -or @($manifest.files).Count -lt 1) { throw 'A complete Denbar package inventory is required.' }
    $names = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($file in $manifest.files) {
        if (-not $file.path -or [IO.Path]::IsPathRooted($file.path) -or $file.path -match '(^|[/\\])\.\.([/\\]|$)|[:\x00-\x1f]' -or
            $file.path -match '^(config[/\\]|denbar-package\.json$)' -or $file.sha256 -notmatch '^[0-9a-fA-F]{64}$' -or $file.size -lt 0 -or -not $names.Add($file.path.Replace('\','/'))) { throw 'Invalid or duplicate package inventory entry.' }
    }
    $identity = Get-DenbarServiceIdentity @{schemaVersion=$DeploymentVersion}
    if ($DeploymentVersion -eq 2) {
        foreach ($required in @('tools/denbar/service-image.ps1','tools/denbar/service-credentials.ps1','Uninstall-Denbar.cmd','Rollback-Denbar.cmd')) {
            if (-not $names.Contains($required)) { throw ('Incomplete runtime package: ' + $required) }
        }
    }
    foreach ($required in @($identity.media,'zlib1.dll','tools/sunshinesvc.exe','assets/web/index.html','tools/denbar/service.ps1','tools/denbar/service-core.ps1','tools/denbar/service-runtime.ps1','Install-Denbar.cmd')) {
        if (-not $names.Contains($required)) { throw ('Incomplete runtime package: ' + $required) }
    }
    $observed = @(Get-DenbarFiles $Root -SkipConfig)
    foreach ($file in $observed) {
        if ($file.path -eq 'denbar-package.json' -or $file.path -like 'config/*') { continue }
        if (-not $names.Contains($file.path)) { throw ('Unlisted runtime file: ' + $file.path) }
    }
    Assert-DenbarFiles $manifest.files $Root
    $hash = Get-DenbarSha256 $manifestPath
    return [pscustomobject]@{root=$Root;id=($manifest.build.sourceCommit.Substring(0,8).ToLowerInvariant()+'-'+$hash.Substring(0,12));manifestHash=$hash;build=$manifest.build;files=@($manifest.files)}
}
function Get-DenbarConfiguration([string]$Root,[switch]$Preview) {
    if (-not $Root) { return [pscustomobject]@{root='';files=@();text='';rewrite=$false;port=47989} }
    $Root = Get-DenbarPath $Root
    if (-not (Test-Path -LiteralPath $Root -PathType Container)) { throw 'Configuration source does not exist.' }
    $files = @(Get-DenbarFiles $Root -MetadataOnly:$Preview)
    $path = Join-Path $Root 'sunshine.conf'
    $text = if (Test-Path -LiteralPath $path) { [Text.UTF8Encoding]::new($false,$true).GetString([IO.File]::ReadAllBytes($path)) } else { '' }
    if($text.IndexOf([char]0) -ge 0){throw 'sunshine.conf must contain UTF-8 text, not UTF-16/NUL data.'}
    $rewrite = $false; $port = 47989
    $seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $lines = @($text -split '(?<=\n)')
    for ($i=0; $i -lt $lines.Count; $i++) {
        $logical=($lines[$i] -split '#',2)[0]
        if ($logical -cnotmatch '^\s*(port|pkey|cert|file_state|credentials_file|file_apps|log_path)\s*=\s*(.*?)\s*$') { continue }
        $key = $Matches[1]; $value = $Matches[2]
        if(-not $seen.Add($key)){continue}
        if($key -eq 'port'){
            if($value -notmatch '^\d+$'){throw 'Configured port must be an integer.'}
            $port=[int]$value;if($port -lt 1029 -or $port -gt 65514){throw 'Configured port is outside the supported range.'};continue
        }
        if (-not $value) { continue }
        if ($value -match '["\x00\r\n]' -or $value.StartsWith('\\')) { throw ('Unsupported configuration path: ' + $key) }
        $resolved = if ([IO.Path]::IsPathRooted($value)) { [IO.Path]::GetFullPath($value) } else { [IO.Path]::GetFullPath((Join-Path $Root $value)) }
        if (-not (Test-DenbarWithin $resolved $Root)) { throw ('External configuration path must be consolidated before installation: ' + $key) }
        Get-DenbarPath $resolved | Out-Null
        if ($key -ne 'log_path' -and -not (Test-Path -LiteralPath $resolved -PathType Leaf)) { throw ('Referenced configuration file is missing: ' + $key) }
        if ([IO.Path]::IsPathRooted($value)) {
            $ending = if ($lines[$i].EndsWith("`r`n")) { "`r`n" } elseif ($lines[$i].EndsWith("`n")) { "`n" } else { '' }
            $comment=if($lines[$i].Contains('#')){' '+$lines[$i].Substring($lines[$i].IndexOf('#')).TrimEnd("`r","`n")}else{''}
            $lines[$i] = $key + ' = ' + $resolved.Substring($Root.Length+1).Replace('\','/') + $comment + $ending
            $rewrite = $true
        }
    }
    return [pscustomobject]@{root=$Root;files=$files;text=($lines -join '');rewrite=$rewrite;port=$port}
}
function Get-DenbarManagedRoot($State,[string]$Base) {
    $root = Get-DenbarPath $State.installRoot
    if ($State.schemaVersion -notin @(1,2) -or -not (Test-DenbarWithin $root $Base) -or $State.wrapper -ine (Join-Path $root 'tools/sunshinesvc.exe') -or $State.configRoot -ine (Join-Path $root 'config')) { throw 'Invalid managed deployment record.' }
    return $root
}
# Match the SCM identity as well as the protected wrapper path before any mutation.
function Test-DenbarRegistration($State,$Service) {
    if (-not $State -or -not $Service) { return $false }
    $identity = Get-DenbarServiceIdentity $State
    return $Service.name -ieq $identity.name -and $Service.display -eq $identity.display -and
        $Service.path -ieq ('"'+$State.wrapper+'"') -and $Service.account -eq 'LocalSystem' -and $Service.mode -eq $identity.mode
}
function Assert-DenbarOwnership($State,$Snapshot,[string]$Base) {
    if (@($Snapshot.legacy).Count) { throw 'A legacy Sunshine service must be handled separately.' }
    if (-not $State) { if ($Snapshot.service) { throw 'An unmanaged streaming service already exists; it will not be adopted.' }; return }
    $root = Get-DenbarManagedRoot $State $Base
    $package = Get-DenbarPackage $root $State.schemaVersion
    if ($package.id -cne $State.packageId -or $package.manifestHash -cne $State.manifestHash) { throw 'Installed package does not match its ownership record.' }
    if (-not (Test-DenbarRegistration $State $Snapshot.service)) { throw 'Service identity no longer matches this managed deployment.' }
}
function Assert-DenbarInstallConflicts($State,$Snapshot,[string]$Base) {
    Assert-DenbarOwnership $State $Snapshot $Base
    foreach ($process in @($Snapshot.processes)) {
        if (-not $State -or $process.path -ine (Join-Path $State.installRoot (Get-DenbarServiceIdentity $State).media) -or $process.parent -ne $Snapshot.service.pid) { throw 'A foreign or unknown Sunshine process is active; exit it explicitly first.' }
    }
    foreach ($listener in @($Snapshot.listeners)) {
        if (-not $State -or $listener.path -ine (Join-Path $State.installRoot (Get-DenbarServiceIdentity $State).media) -or $listener.parent -ne $Snapshot.service.pid) { throw 'A required port is occupied or its owner is unknown.' }
    }
}
function Get-DenbarInstallSource([string]$PackageRoot,$Record,[bool]$Detached,[string]$ConfigSource) {
    if ($Record -and -not $Detached) {
        if ($ConfigSource -and (Get-DenbarPath $ConfigSource) -ine $Record.configRoot) { throw 'An upgrade always preserves the existing managed configuration.' }
        return $Record.configRoot
    }
    if ($ConfigSource) { return Get-DenbarPath $ConfigSource }
    if ($Record) {
        if (-not (Test-Path -LiteralPath $Record.configRoot -PathType Container)) {
            throw ('The previous managed service is absent and its configuration is missing: '+$Record.configRoot+'. Supply -ConfigSource with a complete retained config directory.')
        }
        return $Record.configRoot
    }
    $besidePackage = Join-Path $PackageRoot 'config'
    if (Test-Path -LiteralPath $besidePackage) { return $besidePackage }
    return ''
}
function New-DenbarServicePlan($Package,$State,$Snapshot,[string]$Base,[string]$ConfigSource,[bool]$AllowStop,[string]$LauncherPath) {
    $Base = Get-DenbarPath $Base
    $record = $State
    $stale = $null
    if ($State -and -not $Snapshot.service) {
        Get-DenbarManagedRoot $State $Base | Out-Null
        $stale = $State
        $State = $null
    }
    Assert-DenbarInstallConflicts $State $Snapshot $Base
    if (-not $LauncherPath) { $LauncherPath = $record.launcherPath }
    if ($State -and $State.schemaVersion -eq 2 -and $State.packageId -ceq $Package.id -and (Test-DenbarServiceImage -ConfigRoot $State.configRoot -LauncherPath $LauncherPath) -and (Initialize-DenbarManagementCredentials -ConfigRoot $State.configRoot -CheckOnly) -and (Get-DenbarConfiguration $State.configRoot -Preview).port -eq $State.basePort) {
        return [pscustomobject]@{kind='unchanged';prior=$State;package=$Package}
    }
    if ($Base -ieq $Package.root -or (Test-DenbarWithin $Base $Package.root) -or ((Test-DenbarWithin $Package.root $Base) -and (-not $record -or $Package.root -ine $record.installRoot))) { throw 'Source package and installation base overlap.' }
    $running = $State -and $Snapshot.service.state -eq 'Running'
    if ($State -and $Snapshot.service.state -notin @('Running','Stopped')) { throw 'Wait for the service to reach a stable state.' }
    if ($running -and -not $AllowStop) { throw 'A running managed service requires -AllowStop for upgrade.' }
    $source = Get-DenbarInstallSource $Package.root $record ([bool]$stale) $ConfigSource
    $config = Get-DenbarConfiguration $source -Preview
    if ($stale -and -not $config.files.Count) { throw 'The retained configuration directory is empty. Supply -ConfigSource with a complete retained config directory.' }
    $transaction = [guid]::NewGuid().ToString('N')
    $target = Join-Path $Base ($Package.id + '-' + $transaction.Substring(0,8))
    $kind = if ($State) { 'upgrade' } elseif ($stale) { 'reinstall' } else { 'fresh' }
    return [pscustomobject]@{kind=$kind;package=$Package;launcherPath=$LauncherPath;prior=$State;staleDeployment=$stale;priorRunning=[bool]$running;configSource=$source;config=$config;target=$target;transaction=$transaction;base=$Base}
}
function Test-DenbarSameRecord($Left,$Right) {
    return (ConvertTo-Json -InputObject $Left -Depth 24 -Compress) -ceq (ConvertTo-Json -InputObject $Right -Depth 24 -Compress)
}
function Open-DenbarDeploymentLock([string]$Root) {
    try { return [IO.File]::Open((Join-Path $Root 'install.lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None) }
    catch { throw 'Another deployment operation holds the machine lock.' }
}
function Copy-DenbarConfiguration($Info,[string]$Destination,$Backend,[bool]$Overwrite=$false,[bool]$Relocate=$true) {
    [IO.Directory]::CreateDirectory($Destination) | Out-Null
    & $Backend.Protect $Destination $true
    foreach ($entry in $Info.files) {
        $target = Join-Path $Destination $entry.path
        [IO.Directory]::CreateDirectory((Split-Path $target)) | Out-Null
        [IO.File]::Copy((Join-Path $Info.root $entry.path),$target,$Overwrite)
    }
    & $Backend.Protect $Destination $true
    Assert-DenbarFiles $Info.files $Destination
    if ($Info.rewrite -and $Relocate) { [IO.File]::WriteAllText((Join-Path $Destination 'sunshine.conf'),$Info.text,[Text.UTF8Encoding]::new($false)); & $Backend.Protect $Destination $true }
    elseif (-not (Test-Path -LiteralPath (Join-Path $Destination 'sunshine.conf'))) { [IO.File]::WriteAllText((Join-Path $Destination 'sunshine.conf'),''); & $Backend.Protect $Destination $true }
}
function Close-DenbarTransaction($Journal,[string]$Data,$Backend) {
    $history = Get-DenbarPath (Join-Path $Data 'history')
    [IO.Directory]::CreateDirectory($history) | Out-Null
    & $Backend.Protect $history $true $false
    $path = Join-Path $Data 'transaction.json'
    if (Test-Path -LiteralPath $path) { [IO.File]::Move($path,(Join-Path $history ($Journal.id+'.json'))) }
}
function Undo-DenbarServiceTransaction($Journal,[string]$Data,$Backend) {
    $snapshot = & $Backend.Snapshot
    $alreadyPrior = Test-DenbarRegistration $Journal.prior $snapshot.service
    $candidate = Test-DenbarRegistration $Journal.next $snapshot.service
    if (@($snapshot.legacy).Count -or ($snapshot.service -and -not ($candidate -or $alreadyPrior))) { throw 'Recovery refuses an unrelated service.' }
    $statePath = Join-Path $Data 'deployment.json'
    $restoreDetachedRecord = $false
    if ($Journal.staleDeployment) {
        $current = Read-DenbarJson $statePath
        $restoreDetachedRecord = -not (Test-DenbarSameRecord $current $Journal.staleDeployment)
        if ($restoreDetachedRecord -and $current -and -not (Test-DenbarSameRecord $current $Journal.next)) {
            throw 'Recovery refuses to overwrite a different deployment record.'
        }
    }
    if(-not $Journal.PSObject.Properties['rollbackPhase']){$Journal|Add-Member -NotePropertyName rollbackPhase -NotePropertyValue 'none'}
    $untouchedPrior=$alreadyPrior -and $snapshot.service.state -eq 'Running' -and -not $Journal.started
    $dataRestored=$Journal.rollbackPhase -in @('configurationRestored','serviceRestored')
    $Journal.phase='rollingBack'
    Write-DenbarJson $Journal (Join-Path $Data 'transaction.json') $Backend
    if ($candidate) {
        & $Backend.Stop $Journal.next
        if ($Journal.prior -and $Journal.next.schemaVersion -ne $Journal.prior.schemaVersion) {
            & $Backend.Remove $Journal.next
        }
    }
    & $Backend.RulesRemove $Journal.next
    if ($Journal.prior) {
        $operators=@($Journal.prior.operators)+@($Journal.prior.operatorSid)+@($Backend.trustedOperators)
        $Journal.prior|Add-Member -NotePropertyName operators -NotePropertyValue @($operators|Where-Object{$_}|Select-Object -Unique) -Force
        # A started candidate may have accepted new pairings. Preserve its latest compatible data.
        if ($Journal.started -and -not $alreadyPrior -and -not $dataRestored -and (Test-Path -LiteralPath (Join-Path $Journal.next.configRoot '.denbar-copy-complete'))) {
            $latest = Get-DenbarConfiguration $Journal.next.configRoot
            $old = Get-DenbarConfiguration $Journal.prior.configRoot
            $rollbackBackup = Join-Path $Journal.backup 'before-rollback'
            if (-not (Test-Path -LiteralPath $rollbackBackup)) { Copy-DenbarConfiguration $old $rollbackBackup $Backend $false $false }
            if ($Journal.next.schemaVersion -eq 2) {
                # Restore the prior image policy while keeping live pairing and credential progress.
                $latest.files = @($latest.files | Where-Object { $_.path -notin @('sunshine.conf','apps.json','denbar-profiles.json','.denbar-copy-complete') })
                $latest.rewrite = $false
            }
            Copy-DenbarConfiguration $latest $Journal.prior.configRoot $Backend $true
        }
        $Journal.rollbackPhase='configurationRestored'
        $restartPrior=$false
        if(-not $untouchedPrior){
            $Journal.prior.basePort=(Get-DenbarConfiguration $Journal.prior.configRoot -Preview).port
            & $Backend.RulesSync $Journal.prior
            if($alreadyPrior -and $snapshot.service.state -eq 'Running' -and $Journal.priorRunning){
                $p=$Journal.prior.basePort;$expected=@(($p-5),$p,($p+1),($p+21))
                $ownedPorts=@($snapshot.listeners|Where-Object{$_.path -ieq (Join-Path $Journal.prior.installRoot (Get-DenbarServiceIdentity $Journal.prior).media) -and $_.parent -eq $snapshot.service.pid -and $_.port -in $expected}|ForEach-Object{$_.port}|Sort-Object -Unique)
                if($ownedPorts.Count -ne 4){& $Backend.Stop $Journal.prior;$restartPrior=$true}
            }
        }
        Write-DenbarJson $Journal (Join-Path $Data 'transaction.json') $Backend
        if(-not $alreadyPrior){& $Backend.Configure $Journal.prior}
        elseif(-not $Journal.priorRunning -and $snapshot.service.state -ne 'Stopped'){& $Backend.Stop $Journal.prior}
        $Journal.rollbackPhase='serviceRestored'
        Write-DenbarJson $Journal (Join-Path $Data 'transaction.json') $Backend
        if ($Journal.priorRunning -and -not $untouchedPrior) {
            if(-not $alreadyPrior -or $snapshot.service.state -ne 'Running' -or $restartPrior){& $Backend.Start $Journal.prior}
            & $Backend.Wait $Journal.prior
        }
        Write-DenbarJson $Journal.prior (Join-Path $Data 'deployment.json') $Backend
    } else {
        if ($snapshot.service) { & $Backend.Remove $Journal.next }
        if ($Journal.staleDeployment) {
            if ($restoreDetachedRecord) {
                $operators = @($Journal.staleDeployment.operators) + @($Journal.staleDeployment.operatorSid) + @($Backend.trustedOperators)
                $Journal.staleDeployment | Add-Member -NotePropertyName operators -NotePropertyValue @($operators | Where-Object { $_ } | Select-Object -Unique) -Force
                Write-DenbarJson $Journal (Join-Path $Data 'transaction.json') $Backend
                Write-DenbarJson $Journal.staleDeployment $statePath $Backend
            }
        } elseif (Test-Path -LiteralPath $statePath) { [IO.File]::Move($statePath,(Join-Path $Data ('failed-state-'+$Journal.id+'.json'))) }
    }
    $Journal.phase = 'rolledBack'
    Write-DenbarJson $Journal (Join-Path $Data 'transaction.json') $Backend
    Close-DenbarTransaction $Journal $Data $Backend
}
# Older installers also granted their operator read access to archived host keys.
# Only visit config paths named by protected deployment records; unrelated versions
# and any operator-provided source outside the managed install base stay untouched.
function Protect-DenbarRetainedSecrets($Record,[string]$Base,[string]$Data,$Backend) {
    $records = @($Record)
    $history = Join-Path $Data 'history'
    if (Test-Path -LiteralPath $history) {
        & $Backend.ValidatePrivate $history
        foreach ($file in @(Get-ChildItem -LiteralPath $history -Filter '*.json' -File)) {
            $event = Read-DenbarJson $file.FullName
            $records += @($event.prior,$event.next,$event.staleDeployment)
        }
    }
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($retained in $records) {
        if (-not $retained -or $retained.schemaVersion -ne 1) { continue }
        Get-DenbarManagedRoot $retained $Base | Out-Null
        if ($seen.Add($retained.configRoot) -and (Test-Path -LiteralPath $retained.configRoot)) {
            & $Backend.ValidatePrivate $retained.configRoot
            & $Backend.Protect $retained.configRoot $true
        }
    }
    $backups = Join-Path $Data 'backups'
    if (Test-Path -LiteralPath $backups) {
        & $Backend.ValidatePrivate $backups
        & $Backend.Protect $backups $true
    }
}
function Invoke-DenbarServiceInstall($Plan,[string]$Data,$Backend) {
    if ($Plan.kind -eq 'unchanged') { return $Plan.prior }
    $Data = Get-DenbarPath $Data
    if($Plan.configSource -and ($Data -ieq $Plan.configSource -or (Test-DenbarWithin $Data $Plan.configSource) -or $Plan.target -ieq $Plan.configSource -or (Test-DenbarWithin $Plan.target $Plan.configSource))){throw 'Configuration source contains a deployment destination.'}
    if (Test-Path -LiteralPath $Data) {
        & $Backend.ValidatePrivate $Data $false
    } else {
        [IO.Directory]::CreateDirectory($Data) | Out-Null
        & $Backend.Protect $Data $true $false
    }
    $lock = Open-DenbarDeploymentLock $Data
    $journal = $null
    $confirmed = $false
    try {
        if (Test-Path -LiteralPath (Join-Path $Data 'transaction.json')) { throw 'An interrupted transaction requires -Action Recover.' }
        $statePath = Join-Path $Data 'deployment.json'
        if (Test-Path -LiteralPath $statePath) { & $Backend.ValidatePrivate $statePath $false }
        $expected = if ($Plan.staleDeployment) { $Plan.staleDeployment } else { $Plan.prior }
        if (-not (Test-DenbarSameRecord (Read-DenbarJson $statePath) $expected)) { throw 'The deployment record changed after planning. Run Install again.' }
        $snapshot = & $Backend.Snapshot
        Assert-DenbarInstallConflicts $Plan.prior $snapshot $Plan.base
        if ($Plan.prior -and $snapshot.service.state -ne $(if ($Plan.priorRunning) { 'Running' } else { 'Stopped' })) { throw 'The service state changed after planning. Run Install again.' }
        if (Test-Path -LiteralPath $Plan.target) { throw 'New version directory already exists; preserve it for inspection.' }
        [IO.Directory]::CreateDirectory($Plan.target) | Out-Null; & $Backend.Protect $Plan.target $false
        foreach ($file in $Plan.package.files) {
            $target = Join-Path $Plan.target $file.path
            [IO.Directory]::CreateDirectory((Split-Path $target)) | Out-Null
            [IO.File]::Copy((Join-Path $Plan.package.root $file.path),$target,$false)
        }
        [IO.File]::Copy((Join-Path $Plan.package.root 'denbar-package.json'),(Join-Path $Plan.target 'denbar-package.json'),$false)
        & $Backend.Protect $Plan.target $false
        Get-DenbarPackage $Plan.target | Out-Null
        $backup = Join-Path $Data ('backups/'+$Plan.transaction)
        [IO.Directory]::CreateDirectory($backup) | Out-Null; & $Backend.Protect $backup $true
        $next = [pscustomobject]@{schemaVersion=2;launcherPath=$Plan.launcherPath;packageId=$Plan.package.id;manifestHash=$Plan.package.manifestHash;installRoot=$Plan.target;configRoot=(Join-Path $Plan.target 'config');wrapper=(Join-Path $Plan.target 'tools/sunshinesvc.exe');basePort=$Plan.config.port;rules=@(('Denbar-'+$Plan.transaction+'-TCP'),('Denbar-'+$Plan.transaction+'-UDP'),('Denbar-'+$Plan.transaction+'-Management'));backup=$backup;operatorSid=$Backend.operatorSid;operators=@($Backend.trustedOperators)}
        $journal = [pscustomobject]@{schemaVersion=1;id=$Plan.transaction;phase='prepared';prior=$Plan.prior;staleDeployment=$Plan.staleDeployment;priorRunning=$Plan.priorRunning;next=$next;backup=$backup;started=$false}
        Write-DenbarJson $journal (Join-Path $Data 'transaction.json') $Backend
        if ($Plan.priorRunning) { & $Backend.Stop $Plan.prior }
        $journal.phase='stopped'; Write-DenbarJson $journal (Join-Path $Data 'transaction.json') $Backend
        if ($expected -and $expected.schemaVersion -eq 1) {
            Protect-DenbarRetainedSecrets $expected $Plan.base $Data $Backend
        }
        $config = Get-DenbarConfiguration $Plan.configSource
        if ($config.port -ne $Plan.config.port -or ($Plan.staleDeployment -and -not $config.files.Count)) { throw 'The configuration changed after planning. Run Install again.' }
        Copy-DenbarConfiguration $config (Join-Path $backup 'config') $Backend $false $false
        Copy-DenbarConfiguration $config $next.configRoot $Backend
        Set-DenbarServiceImage -ConfigRoot $next.configRoot -LauncherPath $next.launcherPath
        Initialize-DenbarManagementCredentials -ConfigRoot $next.configRoot
        [IO.File]::WriteAllText((Join-Path $next.configRoot '.denbar-copy-complete'),$Plan.transaction)
        & $Backend.Protect $next.configRoot $true
        Write-DenbarJson ([ordered]@{files=$config.files;rewrittenInternalPaths=$config.rewrite}) (Join-Path $backup 'config-inventory.json') $Backend
        & $Backend.RulesAdd $next
        $journal.phase='switching'; Write-DenbarJson $journal (Join-Path $Data 'transaction.json') $Backend
        if ($Plan.prior) {
            & $Backend.RulesRemove $Plan.prior
            if ($Plan.prior.schemaVersion -ne $next.schemaVersion) {
                & $Backend.Remove $Plan.prior
            }
        }
        & $Backend.Configure $next
        if ($Plan.kind -in @('fresh','reinstall') -or $Plan.priorRunning) {
            $journal.started=$true; Write-DenbarJson $journal (Join-Path $Data 'transaction.json') $Backend
            & $Backend.Start $next; & $Backend.Wait $next
        }
        Write-DenbarJson $next $statePath $Backend
        $journal.phase='confirmed'; Write-DenbarJson $journal (Join-Path $Data 'transaction.json') $Backend
        $confirmed = $true
        Close-DenbarTransaction $journal $Data $Backend
        return $next
    } catch {
        $original = $_.Exception.Message
        if (-not $confirmed -and $journal -and $journal.phase -eq 'confirmed') {
            # The atomic journal replacement can succeed before its final ACL check fails.
            $persisted = Read-DenbarJson (Join-Path $Data 'transaction.json')
            $confirmed = $persisted.id -ceq $journal.id -and $persisted.phase -eq 'confirmed'
        }
        if ($confirmed) { throw ('The installation is committed. Run -Action Recover to finish archiving. '+$original) }
        if ($journal -and $journal.staleDeployment -and $journal.started) {
            $original += ' Candidate config is retained at '+$journal.next.configRoot+'.'
        }
        if ($journal) {
            try { Undo-DenbarServiceTransaction $journal $Data $Backend }
            catch { throw ($original + ' Recovery also failed: ' + $_.Exception.Message + ' Keep all versions/backups; run -Action Recover after resolving ownership.') }
        }
        throw $original
    } finally { $lock.Dispose() }
}

# Find the exact predecessor recorded by the upgrade that installed this version.
function Get-DenbarRollbackSource($State,[string]$Data,[string]$Base,$Backend) {
    if (-not $State) { throw 'No managed upgrade can be rolled back.' }
    $backup = Get-DenbarPath $State.backup
    $id = Split-Path $backup -Leaf
    if ($id -notmatch '^[0-9a-f]{32}$' -or $backup -ine (Join-Path $Data ('backups/'+$id))) { throw 'Invalid upgrade backup.' }
    $history = Join-Path $Data ('history/'+$id+'.json')
    & $Backend.ValidatePrivate $history $false
    & $Backend.ValidatePrivate $backup
    $source = Read-DenbarJson $history
    if ($source.phase -cne 'confirmed' -or $source.id -cne $id -or -not $source.prior -or
        $source.next.packageId -cne $State.packageId -or $source.next.installRoot -ine $State.installRoot) { throw 'No confirmed predecessor is available for this installation.' }
    $root = Get-DenbarManagedRoot $source.prior $Base
    $package = Get-DenbarPackage $root $source.prior.schemaVersion
    if ($package.id -cne $source.prior.packageId -or $package.manifestHash -cne $source.prior.manifestHash) { throw 'Previous package no longer matches its protected record.' }
    & $Backend.ValidatePrivate $source.prior.configRoot
    return $source
}
function Invoke-DenbarServiceRollback($State,[string]$Data,[string]$Base,$Backend,[bool]$AllowStop) {
    $lock = Open-DenbarDeploymentLock $Data
    try {
        $journalPath = Join-Path $Data 'transaction.json'
        if (Test-Path -LiteralPath $journalPath) { throw 'An interrupted transaction requires -Action Recover.' }
        if (-not (Test-DenbarSameRecord (Read-DenbarJson (Join-Path $Data 'deployment.json')) $State)) { throw 'The deployment changed after planning rollback.' }
        $source = Get-DenbarRollbackSource $State $Data $Base $Backend
        $snapshot = & $Backend.Snapshot
        Assert-DenbarInstallConflicts $State $snapshot $Base
        if ($snapshot.service.state -notin @('Running','Stopped')) { throw 'Wait for a stable service state before rollback.' }
        $running = $snapshot.service.state -eq 'Running'
        if ($running -and -not $AllowStop) { throw 'A running service requires -AllowStop after draining.' }
        $source.id = [guid]::NewGuid().ToString('N')
        $source.phase = 'rollingBack'
        $source.started = $true
        $source.priorRunning = $running
        $source.next = $State
        Write-DenbarJson $source $journalPath $Backend
        Undo-DenbarServiceTransaction $source $Data $Backend
        return Read-DenbarJson (Join-Path $Data 'deployment.json')
    } finally { $lock.Dispose() }
}

# Finish a journaled removal under the caller's deployment lock. The detached ledger,
# keys, settings, previous payloads and backups remain available for reinstallation.
function Complete-DenbarServiceUninstall($Journal,[string]$Data,[string]$Base,$Backend) {
    $state = $Journal.prior
    Get-DenbarManagedRoot $state $Base | Out-Null
    $record = Read-DenbarJson (Join-Path $Data 'deployment.json')
    if (-not (Test-DenbarSameRecord $record $state)) { throw 'Uninstall ownership changed. Preserve the transaction for inspection.' }
    $snapshot = & $Backend.Snapshot
    if ($snapshot.service) {
        Assert-DenbarInstallConflicts $state $snapshot $Base
        & $Backend.Stop $state
    } else {
        Assert-DenbarInstallConflicts $null $snapshot $Base
    }
    & $Backend.RulesRemove $state
    if ($snapshot.service) { & $Backend.Remove $state }
    Close-DenbarTransaction $Journal $Data $Backend
    return $state
}
function Invoke-DenbarServiceUninstall($State,[string]$Data,[string]$Base,$Backend,[bool]$AllowStop) {
    if (-not $State) {
        Assert-DenbarInstallConflicts $null (& $Backend.Snapshot) $Base
        return
    }
    $lock = Open-DenbarDeploymentLock $Data
    try {
        $journalPath = Join-Path $Data 'transaction.json'
        $journal = Read-DenbarJson $journalPath
        if ($journal) { throw 'An interrupted transaction requires -Action Recover.' }
        $record = Read-DenbarJson (Join-Path $Data 'deployment.json')
        if (-not (Test-DenbarSameRecord $record $State)) { throw 'The deployment record changed. Run Uninstall again.' }
        $snapshot = & $Backend.Snapshot
        if (-not $snapshot.service) {
            Assert-DenbarInstallConflicts $null $snapshot $Base
            return $State
        }
        Assert-DenbarInstallConflicts $State $snapshot $Base
        if ($snapshot.service.state -notin @('Running','Stopped')) { throw 'Wait for a stable service state before uninstalling.' }
        if ($snapshot.service.state -eq 'Running' -and -not $AllowStop) { throw 'A running service requires -AllowStop after draining.' }
        $journal = [pscustomobject]@{schemaVersion=1;operation='uninstall';id=[guid]::NewGuid().ToString('N');prior=$State}
        Write-DenbarJson $journal $journalPath $Backend
        return Complete-DenbarServiceUninstall $journal $Data $Base $Backend
    } finally { $lock.Dispose() }
}

function Invoke-DenbarServiceRecovery([string]$Data,$Backend,[string]$Base) {
    $Data = Get-DenbarPath $Data
    & $Backend.ValidatePrivate $Data $false
    $lock = Open-DenbarDeploymentLock $Data
    try {
        $journalPath = Join-Path $Data 'transaction.json'
        if (Test-Path -LiteralPath $journalPath) { & $Backend.ValidatePrivate $journalPath $false }
        $statePath = Join-Path $Data 'deployment.json'
        if (Test-Path -LiteralPath $statePath) { & $Backend.ValidatePrivate $statePath $false }
        $journal = Read-DenbarJson $journalPath
        if (-not $journal) { return Read-DenbarJson (Join-Path $Data 'deployment.json') }
        if ($journal.schemaVersion -ne 1 -or $journal.id -notmatch '^[0-9a-f]{32}$') { throw 'Invalid recovery journal.' }
        if ($journal.operation -eq 'uninstall') { return Complete-DenbarServiceUninstall $journal $Data $Base $Backend }
        if ($journal.staleDeployment) {
            if ($journal.prior) { throw 'Invalid recovery journal with both a prior service and a detached record.' }
            Get-DenbarManagedRoot $journal.staleDeployment (Get-DenbarPath $Base) | Out-Null
        }
        foreach ($state in @($journal.next,$journal.prior)) {
            if (-not $state) { continue }
            $root = Get-DenbarManagedRoot $state (Get-DenbarPath $Base)
            $package = Get-DenbarPackage $root $State.schemaVersion
            if ($package.id -cne $state.packageId) { throw 'Recovery payload identity differs.' }
        }
        $backup = Get-DenbarPath $journal.backup
        if (-not (Test-DenbarWithin $backup (Join-Path $Data 'backups'))) { throw 'Recovery backup escaped the protected data root.' }
        & $Backend.ValidatePrivate $backup
        if ($journal.phase -eq 'confirmed') {
            $state = Read-DenbarJson (Join-Path $Data 'deployment.json')
            Assert-DenbarOwnership $state (& $Backend.Snapshot) $Base
            if ($state.installRoot -ine $journal.next.installRoot) { throw 'Confirmed journal differs from ownership record.' }
            Close-DenbarTransaction $journal $Data $Backend
            return $state
        }
        Undo-DenbarServiceTransaction $journal $Data $Backend
        return Read-DenbarJson (Join-Path $Data 'deployment.json')
    } finally { $lock.Dispose() }
}
