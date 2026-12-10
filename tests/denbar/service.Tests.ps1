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
function Package([string]$Name,[string]$Payload='first',[switch]$Legacy) {
    $root = Join-Path $fixture $Name
    $media = if ($Legacy) { 'sunshine.exe' } else { 'denbar-stream.exe' }
    $names = @($media,'zlib1.dll','tools/sunshinesvc.exe','assets/web/index.html','tools/denbar/service.ps1','tools/denbar/service-core.ps1','tools/denbar/service-runtime.ps1','Install-Denbar.cmd')
    if (-not $Legacy) { $names += @('tools/denbar/service-image.ps1','tools/denbar/service-credentials.ps1','Uninstall-Denbar.cmd','Rollback-Denbar.cmd') }
    $files = @(foreach ($name in $names) {
        $path = Join-Path $root $name
        [IO.Directory]::CreateDirectory((Split-Path $path)) | Out-Null
        [IO.File]::WriteAllText($path,($Payload + $name),$utf8)
        @{path=$name;size=(Get-Item -LiteralPath $path).Length;sha256=(Get-FileHash -LiteralPath $path).Hash.ToLowerInvariant()}
    })
    [IO.File]::WriteAllText((Join-Path $root 'denbar-package.json'),(@{schemaVersion=1;build=@{sourceCommit=('a'*40);sourceDirty=$false};files=$files}|ConvertTo-Json -Depth 5),$utf8)
    return $root
}
function Test-DenbarWindowsAncestors {}
function Set-TestPairingProgress($State,[string]$Value) {
    $path = Join-Path $State.configRoot 'sunshine_state.json'
    $pairing = Read-DenbarJson $path
    $pairing | Add-Member -NotePropertyName progress -NotePropertyValue $Value -Force
    [IO.File]::WriteAllText($path,($pairing | ConvertTo-Json -Depth 12),$utf8)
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
        Configure = { param($State) $script:model.events.Add('configure'); if($script:model.service -and ($script:model.service.state -ne 'Stopped' -or $script:model.service.name -ne (Get-DenbarServiceIdentity $State).name)){throw 'Cannot reconfigure a running service.'}; $script:model.service=@{path=('"'+$State.wrapper+'"');name=(Get-DenbarServiceIdentity $State).name;display=(Get-DenbarServiceIdentity $State).display;state='Stopped';account='LocalSystem';mode=(Get-DenbarServiceIdentity $State).mode;pid=10} }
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
    Assert ($package.files.Count -eq 12) 'Manifest must cover the complete fixture.'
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
    foreach ($name in @('sunshine.conf','credentials/cakey.pem','credentials/cacert.pem','sunshine_state.json','denbar-profiles.previous.json')) {
        [IO.File]::WriteAllText((Join-Path $config $name),$(if($name -eq 'sunshine.conf'){''}elseif($name -eq 'sunshine_state.json'){'{}'}else{'retained-'+$name}),$utf8)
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
    Assert (Test-DenbarServiceImage $installed.configRoot) 'New service image must be configured.'
    Assert ($script:model.service.name -eq 'denbar-stream' -and $script:model.service.mode -eq 'Auto') 'Cold boot requires the denbar-stream automatic service.'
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
    Set-TestPairingProgress $state 'pairing after port rollback'
    Write-DenbarJson $savedPortJournal (Join-Path $data 'transaction.json') $backend
    Invoke-DenbarServiceRecovery $data $backend $base|Out-Null
    Assert ((Read-DenbarJson (Join-Path $data 'deployment.json')).basePort -eq 50000 -and $script:model.syncedPort -eq 50000) 'Repeated port recovery must keep readiness and owned rules on the actual retained port.'
    Assert ((Read-DenbarJson (Join-Path $state.configRoot 'sunshine_state.json')).progress -ceq 'pairing after port rollback') 'Repeated port recovery must preserve post-rollback pairing progress.'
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
    Assert (Test-Path -LiteralPath (Join-Path $state.installRoot 'config/denbar-profiles.previous.json')) 'Profile recovery metadata must not be deleted.'
    $script:model.fail=''
    $next = Invoke-DenbarServiceInstall (New-DenbarServicePlan $second $state (& $backend.Snapshot) $base '' $true) $data $backend
    Assert ($next.packageId -eq $second.id) 'Managed upgrade must commit the new version.'
    Assert (Test-Path -LiteralPath $state.installRoot) 'Upgrade must retain the old version.'
    Assert ([bool](Get-Command Invoke-DenbarServiceRecovery -ErrorAction SilentlyContinue)) 'Crash recovery API is not implemented.'
    $pending=[pscustomobject]@{schemaVersion=1;id=[guid]::NewGuid().ToString('N');phase='switching';prior=$state;priorRunning=$true;next=$next;backup=$next.backup;started=$true}
    Set-TestPairingProgress $next 'new pairing progress'
    Write-DenbarJson $pending (Join-Path $data 'transaction.json') $backend
    Invoke-DenbarServiceRecovery $data $backend $base | Out-Null
    Assert ((Read-DenbarJson (Join-Path $data 'deployment.json')).installRoot -eq $state.installRoot) 'Crash recovery must restore old ownership.'
    Assert ((Read-DenbarJson (Join-Path $state.configRoot 'sunshine_state.json')).progress -ceq 'new pairing progress') 'Rollback must retain new pairings accepted by the candidate.'
    Assert (-not(Test-Path -LiteralPath (Join-Path $data 'transaction.json'))) 'Completed recovery must archive its journal.'
    Set-TestPairingProgress $state 'pairing after prior restart'
    Set-TestPairingProgress $next 'stale candidate data'
    $pending.id=[guid]::NewGuid().ToString('N')
    $backend.trustedOperators=@('S-1-5-21-1-2-3-1001')
    Write-DenbarJson $pending (Join-Path $data 'transaction.json') $backend
    Invoke-DenbarServiceRecovery $data $backend $base | Out-Null
    Assert ((Read-DenbarJson (Join-Path $state.configRoot 'sunshine_state.json')).progress -ceq 'pairing after prior restart') 'Repeated rollback must never overwrite pairings accepted after the prior service resumed.'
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

    # Build an actual V1 ledger and package; legacy binaries never qualify as new media.
    $legacyBase = Join-Path $fixture 'legacy-base'
    $legacyData = Join-Path $fixture 'legacy-data'
    $legacyRoot = Package 'legacy-base/old' 'legacy' -Legacy
    $legacyPackage = Get-DenbarPackage $legacyRoot 1
    Reject { Get-DenbarPackage $legacyRoot } 'Legacy packages must not install as the new release.'
    $legacy = [pscustomobject]@{schemaVersion=1;packageId=$legacyPackage.id;manifestHash=$legacyPackage.manifestHash;installRoot=$legacyRoot;configRoot=(Join-Path $legacyRoot 'config');wrapper=(Join-Path $legacyRoot 'tools/sunshinesvc.exe');basePort=47989;rules=@('oldtcp','oldudp')}
    [IO.Directory]::CreateDirectory($legacy.configRoot) | Out-Null
    [IO.Directory]::CreateDirectory($legacyData) | Out-Null
    [IO.File]::WriteAllText((Join-Path $legacy.configRoot 'sunshine.conf'),'# old image',$utf8)
    [IO.File]::WriteAllText((Join-Path $legacy.configRoot 'apps.json'),'{"apps":[],"env":{}}',$utf8)
    [IO.File]::WriteAllText((Join-Path $legacy.configRoot 'sunshine_state.json'),'{"root":{"uniqueid":"legacy-host","named_devices":[{"uuid":"legacy-client"}]}}',$utf8)
    $legacyBackend = Model
    & $legacyBackend.Configure $legacy
    & $legacyBackend.Start $legacy
    Write-DenbarJson $legacy (Join-Path $legacyData 'deployment.json') $legacyBackend
    $unexpected = & $legacyBackend.Snapshot
    $unexpected.service.name = 'foreign'
    Reject { New-DenbarServicePlan $package $legacy $unexpected $legacyBase '' $true } 'Matching paths alone do not authorize renaming a foreign SCM service.'
    $unexpected.service.name = 'SunshineService'
    $script:model.fail='wait'
    $migration = New-DenbarServicePlan $package $legacy (& $legacyBackend.Snapshot) $legacyBase '' $true
    Reject { Invoke-DenbarServiceInstall $migration $legacyData $legacyBackend } 'A failed migration must surface.'
    Assert ($script:model.service.name -eq 'SunshineService' -and $script:model.service.state -eq 'Running' -and $script:model.service.mode -eq 'Manual') 'Migration rollback must restore the V1 service identity and startup mode.'
    Assert ([IO.File]::ReadAllText((Join-Path $legacy.configRoot 'sunshine.conf')) -ceq '# old image') 'Rollback must restore the old image settings.'
    Assert ([IO.File]::ReadAllText((Join-Path $legacy.configRoot 'apps.json')) -ceq '{"apps":[],"env":{}}') 'Rollback must preserve the old app catalog.'
    $migration = New-DenbarServicePlan $package (Read-DenbarJson (Join-Path $legacyData 'deployment.json')) (& $legacyBackend.Snapshot) $legacyBase '' $true
    $migrated = Invoke-DenbarServiceInstall $migration $legacyData $legacyBackend
    Assert ($migrated.schemaVersion -eq 2 -and $script:model.service.name -eq 'denbar-stream' -and $script:model.service.display -eq 'denbar-stream') 'Successful migration must commit the new service registration and ledger.'
    Assert ($script:model.service.mode -eq 'Auto' -and $script:model.service.state -eq 'Running') 'Migrated running services must restart automatically.'
    Reject { Invoke-DenbarServiceRollback $migrated $legacyData $legacyBase $legacyBackend $false } 'Planned rollback must not interrupt an undrained running service.'
    $oldService = Invoke-DenbarServiceRollback $migrated $legacyData $legacyBase $legacyBackend $true
    Assert ($oldService.schemaVersion -eq 1 -and $script:model.service.name -eq 'SunshineService') 'Planned rollback must restore the archived legacy identity.'
    & $legacyBackend.Stop $oldService
    $faultyFirewall = $legacyBackend.Clone()
    $failedRuleRemovals = [Collections.Generic.List[int]]::new()
    $faultyFirewall.RulesRemove = {
        param($State)
        $failedRuleRemovals.Add($State.schemaVersion)
        throw 'Injected firewall rule association failure.'
    }
    $migration = New-DenbarServicePlan $package $oldService (& $legacyBackend.Snapshot) $legacyBase '' $false
    Reject { Invoke-DenbarServiceInstall $migration $legacyData $faultyFirewall } 'A failed upgrade and failed compensation must leave a recoverable transaction.'
    Assert (($failedRuleRemovals -join ',') -eq '1,2') 'The upgrade must attempt to remove the old rules and compensation must attempt to remove the candidate rules.'
    $legacyJournal = Join-Path $legacyData 'transaction.json'
    Assert ((Read-DenbarJson $legacyJournal).phase -ceq 'rollingBack') 'The unfinished rollback must be persisted for the next installer.'
    $recovered = Invoke-DenbarServiceRecovery $legacyData $legacyBackend $legacyBase
    Assert ($recovered.installRoot -ceq $oldService.installRoot -and $script:model.service.name -eq 'SunshineService' -and $script:model.service.state -eq 'Stopped') 'Explicit recovery must restore the stopped legacy service.'
    Assert ((Read-DenbarJson (Join-Path $recovered.configRoot 'sunshine_state.json')).root.named_devices[0].uuid -ceq 'legacy-client') 'Recovery must preserve the old paired client.'
    Assert (-not (Test-Path -LiteralPath $legacyJournal)) 'Completed legacy migration recovery must archive the interrupted transaction.'
    $migration = New-DenbarServicePlan $package $recovered (& $legacyBackend.Snapshot) $legacyBase '' $false
    $migrated = Invoke-DenbarServiceInstall $migration $legacyData $legacyBackend
    Assert ($script:model.service.name -eq 'denbar-stream' -and $script:model.service.state -eq 'Stopped' -and $script:model.service.mode -eq 'Auto') 'Retry must install the automatic service while preserving the operator stop.'
    Assert ((Read-DenbarJson (Join-Path $migrated.configRoot 'sunshine_state.json')).root.named_devices[0].uuid -ceq 'legacy-client') 'Retry must carry the paired client into the new installation.'
    & $legacyBackend.Start $migrated
    Reject { Invoke-DenbarServiceUninstall $migrated $legacyData $legacyBase $legacyBackend $false } 'Uninstall must require explicit permission to interrupt a running service.'
    Assert ($script:model.service.state -eq 'Running') 'Rejected uninstall must leave the running installation intact.'
    $savedRemove = $legacyBackend.Remove
    $legacyBackend.Remove = { throw 'Injected interrupted removal.' }
    Reject { Invoke-DenbarServiceUninstall $migrated $legacyData $legacyBase $legacyBackend $true } 'Interrupted uninstall must be reported.'
    Assert ((Read-DenbarJson (Join-Path $legacyData 'transaction.json')).operation -eq 'uninstall') 'Interrupted uninstall must remain recoverable.'
    $legacyBackend.Remove = $savedRemove
    Invoke-DenbarServiceRecovery $legacyData $legacyBackend $legacyBase | Out-Null
    Assert (-not $script:model.service -and (Test-Path -LiteralPath $migrated.configRoot)) 'Recovery must complete uninstall and retain private configuration.'
    $eventsBefore = $script:model.events.Count
    Invoke-DenbarServiceUninstall $migrated $legacyData $legacyBase $legacyBackend $true | Out-Null
    Assert ($script:model.events.Count -eq $eventsBefore) 'Repeating a completed uninstall must have no side effects.'
    $backend = Model

    $entry = Package 'detached entry point' 'entry'
    $entryTools = Join-Path $entry 'tools/denbar'
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '../../tools/denbar/service-image.ps1'),(Join-Path $PSScriptRoot '../../tools/denbar/service-credentials.ps1') -Destination $entryTools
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
    $script:DenbarTrustedOperators = @('S-1-5-21-1-2-3-1001')
    Assert (@(Get-DenbarPrivateReaders 'C:\Program Files\DenbarStream\version\config\credentials\key.pem').Count -eq 0) 'A deployment operator must not be granted access to service secrets.'
    Assert (@(Get-DenbarPrivateReaders 'C:\ProgramData\DenbarStream\backups\version\config-inventory.json').Count -eq 0) 'Backups must stay restricted to the service and administrators.'
    Assert (@(Get-DenbarPrivateReaders 'C:\ProgramData\DenbarStream\deployment.json') -contains $script:DenbarTrustedOperators[0]) 'Deployment metadata must remain readable to the recorded operator.'
    $instanceSid = 'S-1-5-80-1271156088-381130952-427989999-1908317318-240213649'
    Assert ((@(Get-DenbarPrivateReaders 'C:/Program Files/DenbarStream/host/config/denbar-management.json') -join ',') -ceq $instanceSid) 'Only the external instance service may read the runtime management handoff.'
    Assert (@(Get-DenbarPrivateReaders 'C:/ProgramData/DenbarStream/backups/version/config/denbar-management.json').Count -eq 0) 'Historical passwords must never be exposed through the archive.'
    $script:capturedRules = @()
    $script:existingRules = @()
    function Get-NetFirewallRule { $script:existingRules }
    function New-NetFirewallRule {
        param($Name,$DisplayName,$Enabled,$Direction,$Program,$Protocol,$LocalPort,$Profile,$RemoteAddress,$Action)
        $script:capturedRules += [pscustomobject]@{name=$Name;program=$Program;ports=$LocalPort;action=$Action;profile=$Profile;remote=$RemoteAddress;protocol=$Protocol}
    }
    Set-DenbarWindowsRules $migrated $false
    $tcpRule = $script:capturedRules[0]
    $blockRule = $script:capturedRules[2]
    Assert ($tcpRule.program -ieq (Join-Path $migrated.installRoot 'denbar-stream.exe') -and $tcpRule.ports -notcontains 47990 -and $tcpRule.ports -contains 47984) 'Media access must only permit the renamed media image and streaming ports.'
    Assert ($tcpRule.action -eq 'Allow' -and $tcpRule.remote -eq 'Any' -and $tcpRule.profile -eq 'Any' -and ($tcpRule.ports -join ',') -eq '47984,47989,48010') 'The edge ACL must be able to authorize routed clients on exactly the media TCP ports.'
    $udpRule = $script:capturedRules[1]
    Assert ($udpRule.protocol -eq 'UDP' -and $udpRule.remote -eq 'Any' -and ($udpRule.ports -join ',') -eq '47998,47999,48000') 'Routed UDP media must use only the three stream ports.'
    $script:capturedRules = @()
    Set-DenbarWindowsRules $legacy $false
    Assert ($script:capturedRules.Count -eq 2 -and $script:capturedRules[0].remote -eq 'LocalSubnet' -and $script:capturedRules[0].profile -eq 'Private') 'Legacy rollback must preserve the original network scope.'
    Assert ($blockRule.action -eq 'Block' -and $blockRule.ports -eq 47990 -and $blockRule.profile -eq 'Any' -and $blockRule.remote.Count -eq 3) 'Remote management must have an explicit block rule that preserves loopback.'
    # NetSecurity binds AssociatedNetFirewallRule to a single CIM instance in Windows PowerShell 5.1.
    function Get-NetFirewallApplicationFilter {
        param([Microsoft.Management.Infrastructure.CimInstance]$AssociatedNetFirewallRule)
        foreach ($program in $script:filterPrograms) { [pscustomobject]@{Program=$program} }
    }
    function Remove-NetFirewallRule {
        param($Name)
        $script:removedRules += $Name
        $script:existingRules = @($script:existingRules | Where-Object { $_.Name -ne $Name })
    }
    function Set-NetFirewallRule {
        param($Name,$Enabled,$Direction,$Program,$Protocol,$LocalPort,$Profile,$RemoteAddress,$Action)
        $script:updatedRules += $Name
    }
    $script:filterPrograms = @(Join-Path $legacy.installRoot 'sunshine.exe')
    $script:existingRules = @(foreach ($name in $legacy.rules) {
        New-CimInstance -ClassName MSFT_NetFirewallRule -Property @{Name=$name} -ClientOnly
    })
    $script:removedRules = @()
    Set-DenbarWindowsRules $legacy $true
    Set-DenbarWindowsRules $legacy $true
    Assert (($script:removedRules -join ',') -ceq ($legacy.rules -join ',')) 'Upgrade and recovery must remove each owned legacy rule once, even on retry.'
    $script:filterPrograms = @(Join-Path $migrated.installRoot 'denbar-stream.exe')
    $script:existingRules = @(foreach ($name in $migrated.rules) {
        New-CimInstance -ClassName MSFT_NetFirewallRule -Property @{Name=$name} -ClientOnly
    })
    $script:updatedRules = @()
    Set-DenbarWindowsRules $migrated $false $true
    Assert (($script:updatedRules -join ',') -ceq ($migrated.rules -join ',')) 'Recovery must resynchronize all existing rules owned by this installation.'
    $script:updatedRules = @()
    $script:removedRules = @()
    Reject { Set-DenbarWindowsRules $migrated $false } 'Adding a new rule must reject an existing name.'
    $firstRule = $script:existingRules[0]
    $script:existingRules = @($firstRule,$firstRule)
    Reject { Set-DenbarWindowsRules $migrated $true } 'Ambiguous rule names must prevent removal.'
    $script:existingRules = @($firstRule)
    $script:filterPrograms = @(Join-Path $fixture 'foreign.exe')
    Reject { Set-DenbarWindowsRules $migrated $true } 'A rule owned by another executable must prevent removal.'
    $script:filterPrograms += Join-Path $migrated.installRoot 'denbar-stream.exe'
    Reject { Set-DenbarWindowsRules $migrated $false $true } 'Ambiguous application filters must prevent synchronization.'
    Assert (!$script:removedRules.Count -and !$script:updatedRules.Count) 'Rejected ownership checks must leave existing rules untouched.'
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
    $rejectedPath = Join-Path $fixture 'previous version [1]\config'
    foreach ($case in @(
        @{sddl='O:BAD:(A;ID;0x40;;;BU)'; private=$false; reason='Non-administrator can modify or replace'; sid='S-1-5-32-545'; rights='DeleteSubdirectoriesAndFiles'; inherited='True'},
        @{sddl='O:BAD:(A;;0x1;;;BU)'; private=$true; reason='Private data permits broad account groups'; sid='S-1-5-32-545'; rights='ReadData'; inherited='False'},
        @{sddl='O:BAD:(A;;0x1;;;NS)'; private=$true; reason='Private data has an unexpected reader'; sid='S-1-5-20'; rights='ReadData'; inherited='False'},
        @{sddl='O:NSD:(A;;FA;;;BA)'; private=$false; reason='Protected object has an untrusted owner'; sid='S-1-5-20'}
    )) {
        $acl = [Security.AccessControl.DirectorySecurity]::new()
        $acl.SetSecurityDescriptorSddlForm($case.sddl)
        $message = ''
        try { Assert-DenbarAccessPolicy $acl $case.private @() $false $rejectedPath } catch { $message = $_.Exception.Message }
        Assert ($message.Contains($case.reason) -and $message.Contains("Path=[$rejectedPath]") -and $message.Contains("SID=[$($case.sid)]")) 'ACL rejection must identify its reason, exact object and principal.'
        if ($case.rights) {
            Assert ($message.Contains("Rights=[$($case.rights)]") -and $message.Contains("Inherited=[$($case.inherited)]")) 'ACL rejection must identify the rights and inheritance of the matching ACE.'
        }
    }
    Reject { New-DenbarWindowsBackend @(@{operatorSid='S-1-5-11'}) } 'Unsafe operator groups must be rejected before setting any ACL.'
    $launchers=Join-Path $PSScriptRoot '../../scripts/denbar'
    foreach($name in @('Install','Start','Stop','Status','Recover','Uninstall','Rollback')){Assert (Test-Path -LiteralPath (Join-Path $launchers ($name+'-Denbar.cmd'))) 'ZIP root launcher is not implemented.'}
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
