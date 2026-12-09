<#
.SYNOPSIS
Install, start, stop, inspect or recover a managed Denbar SYSTEM service.
.DESCRIPTION
Run from a complete extracted Windows ZIP. Unknown existing services are never adopted.
Install supports -ConfigSource for same-machine migration and -AllowStop for a running managed upgrade.
If the managed service was deleted, Install imports its retained config and archives the old record.
If that config is missing, supply -ConfigSource with a complete retained configuration.
Status and -WhatIf are read-only. No driver, profile qualification or UAC policy is changed.
#>
[CmdletBinding(SupportsShouldProcess=$true)]
param(
    [ValidateSet('Install','Start','Stop','Status','Recover','Uninstall','Rollback')][string]$Action='Install',
    [string]$PackageRoot,
    [string]$InstallBase,
    [string]$ConfigSource,
    [string]$LauncherPath,
    [switch]$AllowStop,
    [switch]$NoElevation,
    [Parameter(DontShow)][switch]$FromSingleFileInstaller,
    [Parameter(DontShow)][string]$ExpectedManifestHash,
    [Parameter(DontShow)][string]$ResultPath,
    [Parameter(DontShow)][string]$OperatorSid
)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'service-core.ps1')
. (Join-Path $PSScriptRoot 'service-runtime.ps1')
if($MyInvocation.InvocationName -eq '.'){return}

function Complete-DenbarCommand($Value,[int]$Code) {
    $json=$Value|ConvertTo-Json -Depth 14
    if($ResultPath){
        $full=Get-DenbarPath $ResultPath
        if($full -notmatch '\\DenbarStream\\ServiceElevation\\[0-9a-f]{32}\\result\.json$'){throw 'Invalid elevation result destination.'}
        [IO.File]::WriteAllText($full,$json,[Text.UTF8Encoding]::new($false))
    }else{Write-Output $json}
    exit $Code
}
function Invoke-DenbarElevation($Package) {
    $stage=Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) ('DenbarStream/ServiceElevation/'+[guid]::NewGuid().ToString('N'))
    Get-DenbarPath $stage|Out-Null
    [IO.Directory]::CreateDirectory($stage)|Out-Null
    $identity=[Security.Principal.WindowsIdentity]::GetCurrent().User
    $acl=[Security.AccessControl.DirectorySecurity]::new();$acl.SetAccessRuleProtection($true,$false);$acl.SetOwner($identity)
    foreach($sid in @($identity.Value,'S-1-5-18','S-1-5-32-544')){$acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new([Security.Principal.SecurityIdentifier]::new($sid),'FullControl','ContainerInherit,ObjectInherit','None','Allow'))}
    Set-Acl -LiteralPath $stage -AclObject $acl
    foreach($name in @('service.ps1','service-core.ps1','service-runtime.ps1','service-image.ps1','service-credentials.ps1')){
        $entry=@($Package.files|Where-Object{$_.path -ceq ('tools/denbar/'+$name)})
        if($entry.Count -ne 1){throw 'Elevation script is absent from package inventory.'}
        $target=Join-Path $stage $name
        [IO.File]::Copy((Join-Path $Package.root $entry[0].path),$target,$false)
        if((Get-DenbarSha256 $target) -cne $entry[0].sha256.ToLowerInvariant()){throw 'Elevation script changed during copying.'}
    }
    $resultFile=Join-Path $stage 'result.json'
    $arguments=[ordered]@{Action=$Action;PackageRoot=$Package.root;InstallBase=$InstallBase;ConfigSource=$ConfigSource;LauncherPath=$LauncherPath;AllowStop=[bool]$AllowStop;NoElevation=$true;ExpectedManifestHash=$Package.manifestHash;ResultPath=$resultFile;OperatorSid=$identity.Value}
    $encoded=New-DenbarElevationCommand (Join-Path $stage 'service.ps1') $arguments
    $process=Start-Process -FilePath "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-EncodedCommand',$encoded) -Verb RunAs -WindowStyle Hidden -Wait -PassThru -ErrorAction Stop
    $response=Read-DenbarJson $resultFile
    if(-not $response){throw 'Elevated operation returned no result; inspect the retained service state before retrying.'}
    Write-Output ($response|ConvertTo-Json -Depth 14)
    exit $process.ExitCode
}
try {
    if($env:OS -ne 'Windows_NT'){throw 'These deployment commands require Windows.'}
    if($FromSingleFileInstaller){$script:DenbarInstallerProcessId=Get-DenbarInstallerParentId}
    if(-not $PackageRoot){$PackageRoot=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))}
    if(-not $InstallBase){$InstallBase=Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'DenbarStream'}
    $InstallBase=Get-DenbarPath $InstallBase
    $data=Get-DenbarPath (Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'DenbarStream')
    $admin=[Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    if($Action -ne 'Status' -and -not $WhatIfPreference -and -not $admin.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){
        if($NoElevation){throw 'Administrator rights are required; no service was changed.'}
        $package=Get-DenbarPackage $PackageRoot
        Invoke-DenbarElevation $package
    }
    $statePath = Join-Path $data 'deployment.json'
    $journalPath = Join-Path $data 'transaction.json'
    $state = Read-DenbarJson $statePath
    $journal = Read-DenbarJson $journalPath
    $states=@($state)
    if($journal){$states+=@($journal.prior,$journal.next)}
    $backend=New-DenbarWindowsBackend $states 47989 $OperatorSid $journal.staleDeployment
    if(Test-Path -LiteralPath $data){Test-DenbarWindowsProtection $data $true $false}
    if($state){Test-DenbarWindowsProtection $statePath $true $false}
    if($journal){Test-DenbarWindowsProtection $journalPath $true $false}
    if($Action -eq 'Install' -and $journal){throw 'An interrupted transaction requires -Action Recover before installation.'}
    $detached = $state -and $Action -in @('Install','Status','Uninstall') -and -not (Get-DenbarWindowsServiceRegistration)
    if ($detached) { Get-DenbarManagedRoot $state $InstallBase | Out-Null }
    $detachedRoot = if ($detached) { $state.installRoot } else { $journal.staleDeployment.installRoot }
    foreach($owned in $states){
        if(-not $owned){continue}
        if($owned.installRoot -ieq $detachedRoot -and -not (Test-Path -LiteralPath $owned.installRoot)){continue}
        if ($Action -eq 'Status') {
            # Credentials and backup directories are service-only. Status verifies public
            # payload hashes in Assert-DenbarOwnership and needs no private config access.
            Test-DenbarWindowsProtection $owned.installRoot $false $false
            continue
        }
        Test-DenbarWindowsProtection $owned.installRoot $false
        if(Test-Path -LiteralPath $owned.configRoot){Test-DenbarWindowsProtection $owned.configRoot $true}
    }
    $port = if ($Action -eq 'Install') {
        $source = Get-DenbarInstallSource $PackageRoot $state $detached $ConfigSource
        (Get-DenbarConfiguration $source -Preview).port
    } elseif ($Action -in @('Status','Uninstall') -and $state) {
        [int]$state.basePort
    } elseif ($Action -eq 'Recover' -and $journal.staleDeployment) {
        [int]$journal.next.basePort
    } elseif ($state) {
        (Get-DenbarConfiguration $state.configRoot -Preview).port
    } elseif ($Action -eq 'Recover' -and $journal.next) {
        [int]$journal.next.basePort
    } else { 47989 }
    $backend=New-DenbarWindowsBackend $states $port $OperatorSid $journal.staleDeployment
    if($Action -eq 'Status'){
        $snapshot=Get-DenbarWindowsSnapshot $port
        if($state -and (-not $detached -or $snapshot.service -or @($snapshot.legacy).Count)){Assert-DenbarOwnership $state $snapshot $InstallBase}
        Complete-DenbarCommand ([ordered]@{success=$true;action=$Action;managed=[bool]($state -and $snapshot.service);staleDeployment=[bool]($state -and -not $snapshot.service);deployment=$state;service=$snapshot.service;processes=$snapshot.processes;pendingRecovery=[bool]$journal}) 0
    }
    $package=Get-DenbarPackage $PackageRoot
    if($ExpectedManifestHash -and $package.manifestHash -cne $ExpectedManifestHash){throw 'Source inventory changed after elevation was requested.'}
    $snapshot=Get-DenbarWindowsSnapshot $port
    if($Action -in @('Start','Stop')){Assert-DenbarOwnership $state $snapshot $InstallBase}
    if($Action -eq 'Install'){
        $plan=New-DenbarServicePlan $package $state $snapshot $InstallBase $ConfigSource ([bool]$AllowStop) $LauncherPath
        if($plan.kind -ne 'unchanged' -and $plan.config.port -ne $port){throw 'The configuration changed during preflight. Run Install again.'}
        if($WhatIfPreference){Complete-DenbarCommand ([ordered]@{success=$true;action=$Action;readOnly=$true;kind=$plan.kind;target=$plan.target;configuration=$plan.configSource}) 0}
        if(-not $PSCmdlet.ShouldProcess($InstallBase,'Install the verified automatic LocalSystem service')){Complete-DenbarCommand @{success=$true;changed=$false} 0}
        $nextWrapper=if($plan.kind -eq 'unchanged'){$state.wrapper}else{Join-Path $plan.target 'tools/sunshinesvc.exe'}
        if($plan.kind -eq 'unchanged'){$backend=New-DenbarWindowsBackend @($state) $state.basePort $OperatorSid}
        else{$backend=New-DenbarWindowsBackend @($plan.prior,@{wrapper=$nextWrapper}) $plan.config.port $OperatorSid $plan.staleDeployment}
        Initialize-DenbarWindowsRoots $InstallBase $data
        $result=Invoke-DenbarServiceInstall $plan $data $backend
        $archivedRecord = if ($plan.staleDeployment) { Join-Path $data ('history/'+$plan.transaction+'.json') }
        Complete-DenbarCommand ([ordered]@{success=$true;action=$Action;kind=$plan.kind;deployment=$result;archivedRecord=$archivedRecord;note='Automatic startup. Verify NVIDIA encoding, audio, input and UAC with the real client; installation does not qualify a media mode.'}) 0
    }
    if($Action -eq 'Rollback'){
        if ($journal) { throw 'An interrupted transaction requires -Action Recover.' }
        $previous = Get-DenbarRollbackSource $state $data $InstallBase $backend
        Assert-DenbarInstallConflicts $state $snapshot $InstallBase
        if ($snapshot.service.state -eq 'Running' -and -not $AllowStop) { throw 'A running service requires -AllowStop after draining.' }
        if ($WhatIfPreference -or -not $PSCmdlet.ShouldProcess($InstallBase,'Restore the previously installed service package')) {
            Complete-DenbarCommand @{success=$true;action=$Action;readOnly=$true;deployment=$previous.prior} 0
        }
        Test-DenbarWindowsProtection $previous.prior.installRoot $false
        $backend = New-DenbarWindowsBackend @($state,$previous.prior) $port $OperatorSid
        $restored = Invoke-DenbarServiceRollback $state $data $InstallBase $backend ([bool]$AllowStop)
        Complete-DenbarCommand @{success=$true;action=$Action;deployment=$restored} 0
    }
    if($Action -eq 'Uninstall'){
        if ($journal) { throw 'An interrupted transaction requires -Action Recover.' }
        if ($snapshot.service) { Assert-DenbarInstallConflicts $state $snapshot $InstallBase }
        else { Assert-DenbarInstallConflicts $null $snapshot $InstallBase }
        if ($snapshot.service.state -eq 'Running' -and -not $AllowStop) { throw 'A running service requires -AllowStop after draining.' }
        if ($WhatIfPreference -or -not $PSCmdlet.ShouldProcess($InstallBase,'Unregister the owned service and remove its firewall rules')) {
            Complete-DenbarCommand @{success=$true;action=$Action;readOnly=$true;deployment=$state} 0
        }
        $retained = Invoke-DenbarServiceUninstall $state $data $InstallBase $backend ([bool]$AllowStop)
        Complete-DenbarCommand @{success=$true;action=$Action;retainedDeployment=$retained} 0
    }
    if($Action -eq 'Recover'){
        if($WhatIfPreference){Complete-DenbarCommand @{success=$true;action=$Action;readOnly=$true;pendingRecovery=[bool]$journal} 0}
        if(-not $PSCmdlet.ShouldProcess($data,'Recover the interrupted managed service transaction')){Complete-DenbarCommand @{success=$true;changed=$false} 0}
        $result=Invoke-DenbarServiceRecovery $data $backend $InstallBase
        Complete-DenbarCommand @{success=$true;action=$Action;deployment=$result} 0
    }
    if(-not $state){throw 'No managed installation exists. Unknown services will not be started or stopped.'}
    if($journal){throw 'An interrupted deployment requires -Action Recover before service control.'}
    if($WhatIfPreference){Complete-DenbarCommand @{success=$true;action=$Action;readOnly=$true;deployment=$state} 0}
    if($Action -eq 'Start' -and $port -ne $state.basePort){throw 'Configured ports changed. Run Install with -AllowStop to refresh the managed firewall rules first.'}
    if(-not $PSCmdlet.ShouldProcess((Get-DenbarServiceIdentity $state).name,$Action)){Complete-DenbarCommand @{success=$true;changed=$false} 0}
    $lock=Open-DenbarDeploymentLock $data
    try{
        Assert-DenbarOwnership $state (& $backend.Snapshot) $InstallBase
        Test-DenbarWindowsProtection $state.installRoot $false
        Test-DenbarWindowsProtection $state.configRoot $true
        if($Action -eq 'Start'){
            if ($state.schemaVersion -eq 2 -and -not (Initialize-DenbarManagementCredentials -ConfigRoot $state.configRoot -CheckOnly)) {
                throw 'Local management credentials must be provisioned before startup. Run Install to repair the image.'
            }
            & $backend.Start $state;& $backend.Wait $state}else{& $backend.Stop $state}
        Complete-DenbarCommand @{success=$true;action=$Action;service=(& $backend.Snapshot).service;deployment=$state} 0
    }finally{$lock.Dispose()}
}catch{
    Complete-DenbarCommand ([ordered]@{success=$false;action=$Action;error=$_.Exception.Message;note='No unrelated service/configuration is intentionally overwritten. Retain logs, all versions and backups when recovery is pending.'}) 1
}
