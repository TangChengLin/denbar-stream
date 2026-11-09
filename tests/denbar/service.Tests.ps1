<# .SYNOPSIS Isolated service deployment regressions; never operates the real SCM or firewall. #>
$ErrorActionPreference = 'Stop'
$moduleRoot = [IO.Path]::Combine($PSHOME,'Modules')
$env:PSModulePath = $moduleRoot + ';' + $env:PSModulePath
Import-Module ([IO.Path]::Combine($moduleRoot,'Microsoft.PowerShell.Utility','Microsoft.PowerShell.Utility.psd1'))
$core = Join-Path $PSScriptRoot '../../tools/denbar/service-core.ps1'
if (Test-Path -LiteralPath $core) { . $core }
$checks = 0
function Assert([bool]$Condition,[string]$Message) { if (-not $Condition) { throw $Message }; $script:checks++ }
function Reject([scriptblock]$Operation,[string]$Message) {
    $rejected = $false
    try { & $Operation | Out-Null } catch { $rejected = $true }
    Assert $rejected $Message
}
Assert ([bool](Get-Command Get-DenbarPackage -ErrorAction SilentlyContinue)) 'Service package API is not implemented.'
$fixture = Join-Path ([IO.Path]::GetTempPath()) ('denbar service & fixture-' + [guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($fixture) | Out-Null
$utf8 = [Text.UTF8Encoding]::new($false)
function Package([string]$Name,[string]$Payload='first') {
    $root = Join-Path $fixture $Name
    $names = @('sunshine.exe','zlib1.dll','tools/sunshinesvc.exe','assets/web/index.html','tools/denbar/service.ps1','tools/denbar/service-core.ps1','tools/denbar/service-runtime.ps1','Install-Denbar.cmd')
    $files = @(foreach ($name in $names) {
        $path = Join-Path $root $name
        [IO.Directory]::CreateDirectory((Split-Path $path)) | Out-Null
        [IO.File]::WriteAllText($path,($Payload + $name),$utf8)
        @{path=$name;size=(Get-Item -LiteralPath $path).Length;sha256=(Get-FileHash -LiteralPath $path).Hash.ToLowerInvariant()}
    })
    [IO.File]::WriteAllText((Join-Path $root 'denbar-package.json'),(@{schemaVersion=1;build=@{sourceCommit=('a'*40);sourceDirty=$false};files=$files}|ConvertTo-Json -Depth 5),$utf8)
    return $root
}
function Model {
    $script:model = @{service=$null;processes=@();listeners=@();legacy=@();events=[Collections.Generic.List[string]]::new();protectedPaths=[Collections.Generic.List[string]]::new();fail='';failedOnce=$false}
    return @{
        Snapshot = { @{service=$script:model.service;processes=$script:model.processes;listeners=$script:model.listeners;legacy=$script:model.legacy} }
        Protect = {
            param($Path,$Private)
            $script:model.events.Add('protect')
            $script:model.protectedPaths.Add($Path)
            $name = Split-Path $Path -Leaf
            $archiveFault = $script:model.fail -eq 'archive' -and $name -eq 'history'
            $confirmedFault = $script:model.fail -eq 'confirmedAcl' -and $name -eq 'transaction.json' -and (Read-DenbarJson $Path).phase -eq 'confirmed'
            if (($archiveFault -or $confirmedFault) -and -not $script:model.failedOnce) {
                $script:model.failedOnce = $true
                throw 'Injected confirmation or archive failure.'
            }
        }
        ValidatePrivate = { param($Path) }
        Stop = { param($State) $script:model.events.Add('stop'); if($script:model.fail -eq 'stop' -and -not $script:model.failedOnce){$script:model.failedOnce=$true;throw 'Injected stop failure.'}; $script:model.service.state='Stopped' }
        Configure = { param($State) $script:model.events.Add('configure'); if($script:model.service -and $script:model.service.state -ne 'Stopped'){throw 'Cannot reconfigure a running service.'}; $script:model.service=@{path=('"'+$State.wrapper+'"');state='Stopped';account='LocalSystem';mode='Manual';pid=10} }
        Start = { param($State) $script:model.events.Add('start'); $script:model.service.state='Running' }
        Wait = { param($State)
            $script:model.events.Add('wait')
            if ($script:model.fail -eq 'wait' -and -not $script:model.failedOnce) { $script:model.failedOnce=$true; throw 'Injected readiness failure.' }
            if($State.basePort -ne (Get-DenbarConfiguration $State.configRoot -Preview).port){throw 'Readiness port differs from the retained configuration.'}
        }
        Remove = { param($State) $script:model.events.Add('remove'); $script:model.service=$null }
        RulesAdd = { param($State) $script:model.events.Add('rules-add') }
        RulesRemove = { param($State) $script:model.events.Add('rules-remove') }
        RulesSync = { param($State) $script:model.events.Add('rules-sync');$script:model.syncedPort=$State.basePort }
    }
}
try {
    $root = Package 'source package'
    $package = Get-DenbarPackage $root
    Assert ($package.files.Count -eq 8) 'Manifest must cover the complete fixture.'
    $previewScript=Join-Path $fixture 'preview.ps1'
    [IO.File]::WriteAllText($previewScript,'[CmdletBinding(SupportsShouldProcess=$true)]param([string]$Root,[string]$Core)'+"`r`n"+'. $Core; $ErrorActionPreference=''Stop''; Get-DenbarPackage $Root | Out-Null',$utf8)
    $previewOutput=& "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $previewScript -Root $root -Core $core -WhatIf 2>&1
    Assert ($LASTEXITCODE -eq 0) ('Read-only package validation under script WhatIf failed: '+($previewOutput -join ' '))
    $original = [IO.File]::ReadAllBytes((Join-Path $root 'zlib1.dll'))
    $corrupt = [byte[]]$original.Clone(); $corrupt[0] = $corrupt[0] -bxor 1
    [IO.File]::WriteAllBytes((Join-Path $root 'zlib1.dll'),$corrupt)
    Reject { Get-DenbarPackage $root } 'Same-length payload corruption must fail.'
    [IO.File]::WriteAllBytes((Join-Path $root 'zlib1.dll'),$original)
    [IO.File]::WriteAllText((Join-Path $root 'unexpected.dll'),'extra')
    Reject { Get-DenbarPackage $root } 'Unlisted DLL must fail.'
    Remove-Item -LiteralPath (Join-Path $root 'unexpected.dll')
    $manifestPath = Join-Path $root 'denbar-package.json'
    $savedManifest = [IO.File]::ReadAllText($manifestPath)
    $bad = $savedManifest | ConvertFrom-Json; $bad.files[0].path='../outside'
    [IO.File]::WriteAllText($manifestPath,($bad|ConvertTo-Json -Depth 6),$utf8)
    Reject { Get-DenbarPackage $root } 'Manifest traversal must fail.'
    [IO.File]::WriteAllText($manifestPath,$savedManifest,$utf8)
    $config = Join-Path $root 'config'
    [IO.Directory]::CreateDirectory((Join-Path $config 'credentials')) | Out-Null
    foreach ($name in @('sunshine.conf','credentials/cakey.pem','credentials/cacert.pem','sunshine_state.json','denbar-profiles.json.journal')) {
        [IO.File]::WriteAllText((Join-Path $config $name),$(if($name -eq 'sunshine.conf'){''}else{'retained-'+$name}),$utf8)
    }
    (Get-Item -LiteralPath (Join-Path $config 'credentials/cakey.pem')).Attributes = [IO.FileAttributes]::Hidden
    $configInfo = Get-DenbarConfiguration $config
    Assert ($configInfo.files.Count -eq 5) 'Empty config and hidden credentials must be inventoried.'
    $profileLock=[IO.File]::Open((Join-Path $config 'denbar-profiles.json.lock'),'OpenOrCreate','ReadWrite','None')
    try {
        Assert ((Get-DenbarPackage $root).id -eq $package.id) 'Runtime configuration locks must not prevent payload validation.'
        Get-DenbarConfiguration $config -Preview | Out-Null
    } finally { $profileLock.Dispose() }
    [IO.File]::WriteAllText((Join-Path $config 'sunshine.conf'),"port = 50000 # inline comment`r`nport = 50100`r`n",$utf8)
    Assert ((Get-DenbarConfiguration $config).port -eq 50000) 'Port comments and duplicate keys must use Sunshine first-value semantics.'
    [IO.File]::WriteAllText((Join-Path $config 'sunshine.conf'),'pkey = C:/outside/private.pem',$utf8)
    Reject { Get-DenbarConfiguration $config } 'External private key path must fail before stop.'
    [IO.File]::WriteAllText((Join-Path $config 'sunshine.conf'),('pkey = '+(Join-Path $config 'credentials/cakey.pem')),$utf8)
    $configInfo = Get-DenbarConfiguration $config
    Assert ($configInfo.text -match 'pkey = credentials/cakey.pem') 'Internal absolute paths must relocate safely.'
    [IO.File]::WriteAllText((Join-Path $config 'sunshine.conf'),'',$utf8)
    $base = Join-Path $fixture 'installed'
    $data = Join-Path $fixture 'machine-data'
    $backend = Model
    $snapshot = & $backend.Snapshot
    $plan = New-DenbarServicePlan $package $null $snapshot $base '' $false
    Assert ($plan.kind -eq 'fresh') 'Unused host must plan a fresh install.'
    Assert ($script:model.events.Count -eq 0 -and -not(Test-Path -LiteralPath $data)) 'Planning must make no mutations.'
    $foreign = @{service=@{path='"C:\Other\tools\sunshinesvc.exe"';account='LocalSystem';mode='Manual';state='Running'};legacy=@();processes=@();listeners=@()}
    Reject { New-DenbarServicePlan $package $null $foreign $base '' $true } 'Foreign service cannot be adopted.'
    Reject { New-DenbarServicePlan $package $null @{service=$null;legacy=@('legacy');processes=@();listeners=@()} $base '' $false } 'Legacy service must conflict.'
    Reject { New-DenbarServicePlan $package $null @{service=$null;legacy=@();processes=@();listeners=@('occupied')} $base '' $false } 'Occupied ports must conflict.'
    Reject { New-DenbarServicePlan $package $null $snapshot $root '' $false } 'Overlapping source and target must fail.'
    $installed = Invoke-DenbarServiceInstall $plan $data $backend
    Assert ($script:model.service.state -eq 'Running') 'Fresh installation must start the service once.'
    Assert (Test-Path -LiteralPath (Join-Path $installed.installRoot 'config/credentials/cakey.pem')) 'Hidden private key must be retained.'
    Assert ((Get-Item -LiteralPath (Join-Path $installed.installRoot 'config/sunshine.conf')).Length -eq 0) 'Empty config must stay empty.'
    $state = Read-DenbarJson (Join-Path $data 'deployment.json')
    $snapshot = & $backend.Snapshot
    $same = New-DenbarServicePlan $package $state $snapshot $base '' $false
    Assert ($same.kind -eq 'unchanged') 'Repeated installation must be idempotent.'
    $events = $script:model.events.Count
    Invoke-DenbarServiceInstall $same $data $backend | Out-Null
    Assert ($script:model.events.Count -eq $events) 'Idempotence must not stop or overwrite the instance.'
    [IO.File]::WriteAllText((Join-Path $state.configRoot 'sunshine.conf'),"port = 50000 # changed after install`r`n",$utf8)
    Reject { New-DenbarServicePlan $package $state $snapshot $base '' $false } 'Changed ports require an explicit managed refresh, not a false no-change result.'
    $portPlan=New-DenbarServicePlan (Get-DenbarPackage $state.installRoot) $state $snapshot $base '' $true
    Assert ($portPlan.kind -eq 'upgrade' -and $portPlan.config.port -eq 50000) 'The installed package can refresh changed port rules into a new sibling version.'
    $script:model.fail='wait';$script:model.failedOnce=$false
    Reject { Invoke-DenbarServiceInstall $portPlan $data $backend } 'Port refresh candidate readiness failure must surface.'
    Assert ((Read-DenbarJson (Join-Path $data 'deployment.json')).basePort -eq 50000) 'Rollback must bind prior readiness to the retained latest port.'
    Assert ($script:model.syncedPort -eq 50000 -and $script:model.service.state -eq 'Running') 'Rollback must synchronize owned firewall rules to the retained port.'
    $script:model.fail='';$state=Read-DenbarJson (Join-Path $data 'deployment.json')
    $savedPortJournal=@(Get-ChildItem -LiteralPath (Join-Path $data 'history') -File|ForEach-Object{Read-DenbarJson $_.FullName}|Where-Object{$_.next.installRoot -eq $portPlan.target})[0]
    $savedPortJournal.id=[guid]::NewGuid().ToString('N');$savedPortJournal.phase='rollingBack'
    [IO.File]::WriteAllText((Join-Path $state.configRoot 'sunshine_state.json'),'pairing after port rollback',$utf8)
    Write-DenbarJson $savedPortJournal (Join-Path $data 'transaction.json') $backend
    Invoke-DenbarServiceRecovery $data $backend $base|Out-Null
    Assert ((Read-DenbarJson (Join-Path $data 'deployment.json')).basePort -eq 50000 -and $script:model.syncedPort -eq 50000) 'Repeated port recovery must keep readiness and owned rules on the actual retained port.'
    Assert ([IO.File]::ReadAllText((Join-Path $state.configRoot 'sunshine_state.json')) -ceq 'pairing after port rollback') 'Repeated port recovery must preserve post-rollback pairing progress.'
    [IO.File]::WriteAllText((Join-Path $state.configRoot 'sunshine.conf'),'',$utf8)
    $state.basePort=47989;Write-DenbarJson $state (Join-Path $data 'deployment.json') $backend
    $snapshot=& $backend.Snapshot
    $secondRoot = Package 'second source' 'second'
    $second = Get-DenbarPackage $secondRoot
    Reject { New-DenbarServicePlan $second $state $snapshot $base '' $false } 'Running upgrade requires explicit AllowStop.'
    $upgrade = New-DenbarServicePlan $second $state $snapshot $base '' $true
    Assert ($upgrade.configSource -eq (Join-Path $state.installRoot 'config')) 'Upgrade must use existing managed config.'
    $script:model.fail = 'wait';$script:model.failedOnce=$false
    Reject { Invoke-DenbarServiceInstall $upgrade $data $backend } 'Injected readiness failure must surface.'
    Assert ($script:model.service.path -eq ('"'+$state.wrapper+'"') -and $script:model.service.state -eq 'Running') 'Failure must restore the old service and running state.'
    Assert ((Read-DenbarJson (Join-Path $data 'deployment.json')).installRoot -eq $state.installRoot) 'Failure must retain old ownership ledger.'
    Assert (Test-Path -LiteralPath (Join-Path $state.installRoot 'config/denbar-profiles.json.journal')) 'Profile recovery metadata must not be deleted.'
    $script:model.fail=''
    $next = Invoke-DenbarServiceInstall (New-DenbarServicePlan $second $state (& $backend.Snapshot) $base '' $true) $data $backend
    Assert ($next.packageId -eq $second.id) 'Managed upgrade must commit the new version.'
    Assert (Test-Path -LiteralPath $state.installRoot) 'Upgrade must retain the old version.'
    Assert ([bool](Get-Command Invoke-DenbarServiceRecovery -ErrorAction SilentlyContinue)) 'Crash recovery API is not implemented.'
    $pending=[pscustomobject]@{schemaVersion=1;id=[guid]::NewGuid().ToString('N');phase='switching';prior=$state;priorRunning=$true;next=$next;backup=$next.backup;started=$true}
    [IO.File]::WriteAllText((Join-Path $next.configRoot 'sunshine_state.json'),'new pairing progress',$utf8)
    Write-DenbarJson $pending (Join-Path $data 'transaction.json') $backend
    Invoke-DenbarServiceRecovery $data $backend $base | Out-Null
    Assert ((Read-DenbarJson (Join-Path $data 'deployment.json')).installRoot -eq $state.installRoot) 'Crash recovery must restore old ownership.'
    Assert ([IO.File]::ReadAllText((Join-Path $state.configRoot 'sunshine_state.json')) -ceq 'new pairing progress') 'Rollback must retain new pairings accepted by the candidate.'
    Assert (-not(Test-Path -LiteralPath (Join-Path $data 'transaction.json'))) 'Completed recovery must archive its journal.'
    [IO.File]::WriteAllText((Join-Path $state.configRoot 'sunshine_state.json'),'pairing after prior restart',$utf8)
    [IO.File]::WriteAllText((Join-Path $next.configRoot 'sunshine_state.json'),'stale candidate data',$utf8)
    $pending.id=[guid]::NewGuid().ToString('N')
    $backend.trustedOperators=@('S-1-5-21-1-2-3-1001')
    Write-DenbarJson $pending (Join-Path $data 'transaction.json') $backend
    Invoke-DenbarServiceRecovery $data $backend $base | Out-Null
    Assert ([IO.File]::ReadAllText((Join-Path $state.configRoot 'sunshine_state.json')) -ceq 'pairing after prior restart') 'Repeated rollback must never overwrite pairings accepted after the prior service resumed.'
    Assert ((Read-DenbarJson (Join-Path $data 'deployment.json')).operators -contains 'S-1-5-21-1-2-3-1001') 'Recovered metadata must retain trusted readers introduced by another operator.'
    $script:model.fail='stop';$script:model.failedOnce=$false
    Reject { Invoke-DenbarServiceInstall (New-DenbarServicePlan $second $state (& $backend.Snapshot) $base '' $true) $data $backend } 'Stop failure must not be hidden.'
    Assert ($script:model.service.state -eq 'Running' -and $script:model.service.path -eq ('"'+$state.wrapper+'"')) 'Stop failure must retain the original running instance.'
    $reinstallData = Join-Path $fixture 'reinstall-data'
    [IO.Directory]::CreateDirectory($reinstallData) | Out-Null
    $reinstallLedger = Join-Path $reinstallData 'deployment.json'
    $reinstallJournal = Join-Path $reinstallData 'transaction.json'
    $backend = Model
    $noService = & $backend.Snapshot
    Write-DenbarJson $state $reinstallLedger $backend
    $reinstall = New-DenbarServicePlan $second $state $noService $base '' $false
    Assert ($reinstall.kind -eq 'reinstall' -and -not $reinstall.prior -and $reinstall.configSource -eq $state.configRoot) 'A deleted managed service must reuse retained config without treating the old service as restorable.'
    Reject { New-DenbarServicePlan $second $state $foreign $base '' $false } 'A detached ledger must not authorize another service.'
    Reject { New-DenbarServicePlan $second $state @{service=$null;legacy=@('legacy');processes=@();listeners=@()} $base '' $false } 'A detached ledger must not authorize a legacy service.'
    Reject { New-DenbarServicePlan $second $state @{service=$null;legacy=@();processes=@('sunshine');listeners=@()} $base '' $false } 'A detached ledger must not authorize an active portable process.'
    $missing = Read-DenbarJson $reinstallLedger
    $missing.installRoot = Join-Path $base 'removed-old-version'
    $missing.configRoot = Join-Path $missing.installRoot 'config'
    $missing.wrapper = Join-Path $missing.installRoot 'tools/sunshinesvc.exe'
    Write-DenbarJson $missing $reinstallLedger $backend
    $oldDigest = Get-DenbarSha256 $reinstallLedger
    Reject { New-DenbarServicePlan $second $missing $noService $base '' $false } 'Missing retained config must require an explicit source.'
    $reinstall = New-DenbarServicePlan $second $missing $noService $base $state.configRoot $false
    Assert ($reinstall.kind -eq 'reinstall' -and $reinstall.configSource -eq $state.configRoot) 'An explicit source must repair a detached record even when its old payload is gone.'
    Assert ((Get-DenbarSha256 $reinstallLedger) -ceq $oldDigest) 'Planning must preserve the active ledger bytes.'
    Write-DenbarJson @{phase='prepared'} $reinstallJournal $backend
    Reject { Invoke-DenbarServiceInstall $reinstall $reinstallData $backend } 'Pending recovery must block a detached install.'
    Remove-Item -LiteralPath $reinstallJournal
    Write-DenbarJson $state $reinstallLedger $backend
    Reject { Invoke-DenbarServiceInstall $reinstall $reinstallData $backend } 'A plan must refuse a newer ledger discovered under the lock.'
    Assert (-not $script:model.service -and -not ($script:model.events -contains 'configure')) 'A changed ledger must be rejected before touching SCM.'
    Assert (-not ($script:model.protectedPaths -contains $reinstallData)) 'A rejected reinstall must not rewrite the ACL of an existing machine data tree.'
    Write-DenbarJson $missing $reinstallLedger $backend
    $script:model.fail = 'wait'
    Reject { Invoke-DenbarServiceInstall $reinstall $reinstallData $backend } 'Detached installation must report failed candidate readiness.'
    Assert (-not $script:model.service -and @($script:model.events | Where-Object { $_ -eq 'configure' }).Count -eq 1) 'Rollback must remove the candidate and leave the deleted service absent.'
    Assert ((Get-DenbarSha256 $reinstallLedger) -ceq $oldDigest) 'Failed reinstall must preserve the old active record.'
    Assert (Test-Path -LiteralPath (Join-Path $reinstall.target 'config/sunshine_state.json')) 'Failed candidate config must be kept for inspection or import.'
    $script:model.fail = ''
    $reinstall = New-DenbarServicePlan $second $missing (& $backend.Snapshot) $base $state.configRoot $false
    $replacement = Invoke-DenbarServiceInstall $reinstall $reinstallData $backend
    $archive = Read-DenbarJson (Join-Path $reinstallData ('history/'+$reinstall.transaction+'.json'))
    Assert ($archive.phase -eq 'confirmed' -and $archive.staleDeployment.installRoot -eq $missing.installRoot) 'Successful reinstall must archive the stale record with the confirmed transaction.'
    Assert ((Read-DenbarJson $reinstallLedger).installRoot -eq $replacement.installRoot -and $script:model.service.state -eq 'Running') 'A confirmed reinstall must replace the active record and start the candidate once.'
    foreach ($file in @('sunshine_state.json','credentials/cakey.pem','credentials/cacert.pem')) {
        Assert ((Get-DenbarSha256 (Join-Path $state.configRoot $file)) -ceq (Get-DenbarSha256 (Join-Path $replacement.configRoot $file))) 'Reinstall must retain pairing and certificate bytes.'
    }
    $archive.id = [guid]::NewGuid().ToString('N')
    $archive.phase = 'switching'
    $recoveryOperator = 'S-1-5-21-1-2-3-1002'
    $backend.trustedOperators = @($recoveryOperator)
    Write-DenbarJson $archive $reinstallJournal $backend
    Invoke-DenbarServiceRecovery $reinstallData $backend $base | Out-Null
    Assert (-not $script:model.service -and (Read-DenbarJson $reinstallLedger).installRoot -eq $missing.installRoot) 'An interruption after the ledger write must restore the detached record and absent service.'
    Assert ((Read-DenbarJson $reinstallLedger).operators -contains $recoveryOperator) 'Rewritten rollback records must include the trusted readers used in their ACL.'
    Assert (-not (Test-Path -LiteralPath $reinstallJournal)) 'Completed detached recovery must archive its transaction.'
    Assert (Test-Path -LiteralPath (Join-Path $replacement.configRoot 'sunshine_state.json')) 'Detached recovery must retain the candidate config.'

    $entry = Package 'detached entry point' 'entry'
    $entryTools = Join-Path $entry 'tools/denbar'
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '../../tools/denbar/service.ps1'),$core -Destination $entryTools
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '../../scripts/denbar/Install-Denbar.cmd') -Destination $entry
    $mockRuntime = @'
$script:RealDenbarPath = ${function:Get-DenbarPath}
function Get-DenbarPath([string]$Path) {
    $machineData = Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'DenbarStream'
    if ($Path -ieq $machineData) { return $env:DENBAR_TEST_DATA }
    & $script:RealDenbarPath $Path
}
function New-DenbarWindowsBackend { return @{} }
function Test-DenbarWindowsProtection {}
function Get-DenbarWindowsServiceRegistration {}
function Get-DenbarWindowsSnapshot { return @{service=$null;legacy=@();processes=@();listeners=@()} }
'@
    [IO.File]::WriteAllText((Join-Path $entryTools 'service-runtime.ps1'),$mockRuntime,$utf8)
    $entryInventory = Join-Path $entry 'denbar-package.json'
    $entryManifest = Read-DenbarJson $entryInventory
    $entryManifest.files = @(Get-DenbarFiles $entry | Where-Object { $_.path -ne 'denbar-package.json' })
    Write-DenbarJson $entryManifest $entryInventory $backend
    $digestBeforePreview = Get-DenbarSha256 $reinstallLedger
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $env:ComSpec
    $start.Arguments = '/d /v:off /s /c ""'+(Join-Path $entry 'Install-Denbar.cmd')+'" -InstallBase "'+$base+'" -ConfigSource "'+$state.configRoot+'" -WhatIf"'
    $start.EnvironmentVariables['DENBAR_TEST_DATA'] = $reinstallData
    $start.EnvironmentVariables['DENBAR_NO_PAUSE'] = '1'
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($start)
    $out = $process.StandardOutput.ReadToEnd()
    $err = $process.StandardError.ReadToEnd()
    $process.WaitForExit()
    Assert ($process.ExitCode -eq 0) ('Packaged Install CMD preview failed: '+$out+' '+$err)
    $preview = $out | ConvertFrom-Json
    Assert ($preview.readOnly -and $preview.kind -eq 'reinstall' -and $preview.configuration -eq $state.configRoot) 'The real ZIP entry point must plan import despite the missing old config and wrapper.'
    Assert ((Get-DenbarSha256 $reinstallLedger) -ceq $digestBeforePreview) 'Install CMD preview must leave the stale record in place.'
    foreach ($failure in @('archive','confirmedAcl')) {
        $script:model.service = $null
        $reinstall = New-DenbarServicePlan $second (Read-DenbarJson $reinstallLedger) (& $backend.Snapshot) $base $state.configRoot $false
        $script:model.fail = $failure
        $script:model.failedOnce = $false
        Reject { Invoke-DenbarServiceInstall $reinstall $reinstallData $backend } 'Post-commit failure must be reported for recovery.'
        Assert ((Read-DenbarJson $reinstallJournal).phase -eq 'confirmed' -and $script:model.service.state -eq 'Running') 'Post-commit failure must not undo a committed installation.'
        $recovered = Invoke-DenbarServiceRecovery $reinstallData $backend $base
        Assert ($recovered.installRoot -eq $reinstall.target -and $script:model.service.state -eq 'Running') 'Recovery must finish archiving the committed installation without stopping it.'
        Assert (-not (Test-Path -LiteralPath $reinstallJournal)) 'The confirmed transaction must be removed from the active cache after recovery.'
    }
    $runtime=Join-Path $PSScriptRoot '../../tools/denbar/service-runtime.ps1'
    if(Test-Path -LiteralPath $runtime){. $runtime}
    Assert ([bool](Get-Command ConvertTo-DenbarPowerShellLiteral -ErrorAction SilentlyContinue)) 'UAC serialization API is not implemented.'
    foreach($value in @('space path','single''quote & (group)!',('unicode-'+[char]0x4e2d+[char]0x6587),'$literal`backtick')){
        $roundtrip=& ([scriptblock]::Create((ConvertTo-DenbarPowerShellLiteral $value)))
        Assert ($roundtrip -ceq $value) 'Elevation arguments must remain literal data.'
    }
    Initialize-DenbarNative
    Assert ([DenbarServiceNative]::IsSystem([uint32]$PID) -eq ([Security.Principal.WindowsIdentity]::GetCurrent().User.Value -eq 'S-1-5-18')) 'Native token inspection must match the actual test identity without changing it.'
    Assert ([bool](Get-Command Assert-DenbarAccessPolicy -ErrorAction SilentlyContinue)) 'Ancestor ACL policy API is not implemented.'
    $safeAcl=[Security.AccessControl.DirectorySecurity]::new();$safeAcl.SetOwner([Security.Principal.SecurityIdentifier]::new('S-1-5-32-544'))
    $safeAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new([Security.Principal.SecurityIdentifier]::new('S-1-5-32-545'),'ReadAndExecute','Allow'))
    Assert-DenbarAccessPolicy $safeAcl $false @() $false
    $unsafeAcl=[Security.AccessControl.DirectorySecurity]::new();$unsafeAcl.SetOwner([Security.Principal.SecurityIdentifier]::new('S-1-5-32-544'))
    $unsafeAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new([Security.Principal.SecurityIdentifier]::new('S-1-5-32-545'),'DeleteSubdirectoriesAndFiles','Allow'))
    Reject { Assert-DenbarAccessPolicy $unsafeAcl $false @() $false } 'An ancestor granting Users DELETE_CHILD must be rejected.'
    Reject { Assert-DenbarAccessPolicy $safeAcl $true @('S-1-5-32-545') $false } 'Broad groups must never become private readers through metadata.'
    Reject { New-DenbarWindowsBackend @(@{operatorSid='S-1-5-11'}) } 'Unsafe operator groups must be rejected before setting any ACL.'
    $launchers=Join-Path $PSScriptRoot '../../scripts/denbar'
    foreach($name in @('Install','Start','Stop','Status','Recover')){Assert (Test-Path -LiteralPath (Join-Path $launchers ($name+'-Denbar.cmd'))) 'ZIP root launcher is not implemented.'}
    $cli=Join-Path $fixture ('cli & ('+[char]0x4e2d+[char]0x6587+')!')
    [IO.Directory]::CreateDirectory((Join-Path $cli 'tools/denbar'))|Out-Null
    Copy-Item -LiteralPath (Join-Path $launchers 'Status-Denbar.cmd') -Destination $cli
    $fake=@'
param([string]$Action,[string]$ConfigSource,[string]$Out)
[IO.File]::WriteAllText($Out,($Action+'|'+$ConfigSource))
exit 24
'@
    [IO.File]::WriteAllText((Join-Path $cli 'tools/denbar/service.ps1'),$fake,$utf8)
    $output=Join-Path $cli 'result.txt';$oldPause=$env:DENBAR_NO_PAUSE;$env:DENBAR_NO_PAUSE='1'
    try {
        $start=[Diagnostics.ProcessStartInfo]::new();$start.FileName=$env:ComSpec
        $start.Arguments='/d /v:off /s /c ""'+(Join-Path $cli 'Status-Denbar.cmd')+'" -ConfigSource "'+$cli+'" -Out "'+$output+'""'
        $start.UseShellExecute=$false;$start.CreateNoWindow=$true;$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
        $process=[Diagnostics.Process]::Start($start);$stdout=$process.StandardOutput.ReadToEnd();$stderr=$process.StandardError.ReadToEnd();$process.WaitForExit()
        if($process.ExitCode -ne 24){Write-Output $stdout;Write-Output $stderr}
        Assert ($process.ExitCode -eq 24) 'CMD launcher must preserve the script exit code.'
        Assert ([IO.File]::ReadAllText($output) -ceq ('Status|'+$cli)) 'CMD must preserve Unicode, ampersand, parentheses and exclamation paths.'
    } finally {$env:DENBAR_NO_PAUSE=$oldPause}
    $fakeElevation=Join-Path $cli 'elevation-target.ps1'
    [IO.File]::WriteAllText($fakeElevation,@'
param([string]$Action,[string]$PackageRoot,[switch]$NoElevation,[string]$Result)
[IO.File]::WriteAllText($Result,(@{action=$Action;root=$PackageRoot;noElevation=[bool]$NoElevation}|ConvertTo-Json))
'@,$utf8)
    $argument='literal'' & ('+[char]0x4e2d+[char]0x6587+')!'
    $encoded=New-DenbarElevationCommand $fakeElevation ([ordered]@{Action='Install';PackageRoot=$argument;NoElevation=$true;Result=$output})
    & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand $encoded
    Assert ($LASTEXITCODE -eq 0) 'Encoded invocation must execute under Windows PowerShell 5.1 without UAC.'
    $decoded=Read-DenbarJson $output
    Assert ($decoded.root -ceq $argument -and $decoded.noElevation -and $decoded.action -eq 'Install') 'Encoded invocation must preserve values and switch booleans.'
    $lock = [IO.File]::Open((Join-Path $data 'install.lock'),'OpenOrCreate','ReadWrite','None')
    try { Reject { Open-DenbarDeploymentLock $data } 'Concurrent deployment must fail.' } finally { $lock.Dispose() }
    Write-Output ('Service regression checks passed: ' + $checks)
} finally {
    $resolved = [IO.Path]::GetFullPath($fixture)
    $prefix = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
    if (-not $resolved.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) { throw 'Unsafe fixture cleanup path.' }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
