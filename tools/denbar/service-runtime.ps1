<# .SYNOPSIS Windows-only service/ACL integration for the Denbar deployment engine. #>
function ConvertTo-DenbarPowerShellLiteral([string]$Value) { return "'" + $Value.Replace("'","''") + "'" }
function New-DenbarElevationCommand([string]$Script,$Arguments) {
    $command = '$ProgressPreference = ''SilentlyContinue''; & ' + (ConvertTo-DenbarPowerShellLiteral $Script)
    foreach ($key in $Arguments.Keys) {
        if ($key -notmatch '^[a-zA-Z]+$') { throw 'Invalid elevation parameter name.' }
        $command += ' -' + $key
        if ($Arguments[$key] -is [bool]) { $command += ':$' + $Arguments[$key].ToString().ToLowerInvariant() }
        else { $command += ' ' + (ConvertTo-DenbarPowerShellLiteral ([string]$Arguments[$key])) }
    }
    return [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
}
function Initialize-DenbarNative {
    if ('DenbarServiceNative' -as [type]) { return }
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Security.Principal;
public static class DenbarServiceNative {
    [DllImport("kernel32.dll",SetLastError=true)] static extern IntPtr OpenProcess(uint access,bool inherit,uint pid);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    [DllImport("advapi32.dll",SetLastError=true)] static extern bool OpenProcessToken(IntPtr process,uint access,out IntPtr token);
    [DllImport("advapi32.dll",SetLastError=true)] static extern bool GetTokenInformation(IntPtr token,int kind,IntPtr data,int size,out int needed);
    [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthorityCount(IntPtr sid);
    [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthority(IntPtr sid,uint index);
    [DllImport("kernel32.dll")] public static extern uint WTSGetActiveConsoleSessionId();
    [DllImport("advapi32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern IntPtr OpenSCManager(string machine,string database,uint access);
    [DllImport("advapi32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern IntPtr OpenService(IntPtr manager,string name,uint access);
    [DllImport("advapi32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool ChangeServiceConfig(IntPtr service,uint type,uint start,uint error,string binary,string group,IntPtr tag,string dependencies,string account,string password,string display);
    [DllImport("advapi32.dll",SetLastError=true)] static extern bool DeleteService(IntPtr service);
    [DllImport("advapi32.dll")] static extern bool CloseServiceHandle(IntPtr handle);
    public static int Integrity(uint pid) {
        IntPtr process=OpenProcess(0x1000,false,pid), token=IntPtr.Zero, data=IntPtr.Zero;
        if(process==IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error());
        try {
            if(!OpenProcessToken(process,8,out token)) throw new Win32Exception(Marshal.GetLastWin32Error());
            int size; GetTokenInformation(token,25,IntPtr.Zero,0,out size); data=Marshal.AllocHGlobal(size);
            if(!GetTokenInformation(token,25,data,size,out size)) throw new Win32Exception(Marshal.GetLastWin32Error());
            IntPtr sid=Marshal.ReadIntPtr(data); uint index=(uint)Marshal.ReadByte(GetSidSubAuthorityCount(sid))-1;
            return Marshal.ReadInt32(GetSidSubAuthority(sid,index));
        } finally {if(data!=IntPtr.Zero)Marshal.FreeHGlobal(data);if(token!=IntPtr.Zero)CloseHandle(token);CloseHandle(process);}
    }
    public static bool IsSystem(uint pid) {
        IntPtr process=OpenProcess(0x1000,false,pid),token=IntPtr.Zero,data=IntPtr.Zero;
        if(process==IntPtr.Zero)throw new Win32Exception(Marshal.GetLastWin32Error());
        try {
            if(!OpenProcessToken(process,8,out token))throw new Win32Exception(Marshal.GetLastWin32Error());
            int size;GetTokenInformation(token,1,IntPtr.Zero,0,out size);data=Marshal.AllocHGlobal(size);
            if(!GetTokenInformation(token,1,data,size,out size))throw new Win32Exception(Marshal.GetLastWin32Error());
            return new SecurityIdentifier(Marshal.ReadIntPtr(data)).Value=="S-1-5-18";
        }finally{if(data!=IntPtr.Zero)Marshal.FreeHGlobal(data);if(token!=IntPtr.Zero)CloseHandle(token);CloseHandle(process);}
    }
    public static void Configure(string name,string display,string wrapper,uint startType,bool remove) {
        IntPtr manager=OpenSCManager(null,null,1);
        if(manager==IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error());
        IntPtr service=IntPtr.Zero;
        try {
            service=OpenService(manager,name,remove?0x10000u:2u);
            if(service==IntPtr.Zero)throw new Win32Exception(Marshal.GetLastWin32Error());
            bool ok=remove?DeleteService(service):ChangeServiceConfig(service,0xffffffff,startType,1,"\""+wrapper+"\"",null,IntPtr.Zero,null,"LocalSystem",null,display);
            if(!ok)throw new Win32Exception(Marshal.GetLastWin32Error());
        } finally {if(service!=IntPtr.Zero)CloseServiceHandle(service);CloseServiceHandle(manager);}
    }
}
'@
}
# Enumerate all current and legacy SCM identities so a duplicate wrapper prevents migration.
function Get-DenbarWindowsServiceRegistration {
    Get-CimInstance Win32_Service -Filter "Name='denbar-stream' OR Name='SunshineService' OR Name='sunshinesvc'" -ErrorAction Stop
}
function Get-DenbarInstallerParentId {
    # The distributable and the media executable deliberately have the same
    # filename. Only NSIS's direct ExecWait parent can be the installer.
    $child = Get-CimInstance Win32_Process -Filter "ProcessId=$PID" -ErrorAction Stop
    $parent = Get-CimInstance Win32_Process -Filter ("ProcessId=" + [int]$child.ParentProcessId) -ErrorAction Stop
    if (!$parent.ExecutablePath -or !$parent.CreationDate -or !$child.CreationDate -or $parent.CreationDate -gt $child.CreationDate -or
        (Get-Item -LiteralPath $parent.ExecutablePath -ErrorAction Stop).VersionInfo.InternalName -cne 'DenbarManagedInstaller') {
        throw 'The managed installer must directly launch its service operation.'
    }
    return [int]$parent.ProcessId
}
function Get-DenbarWindowsSnapshot([int]$Port=47989) {
    $registrations = @(Get-DenbarWindowsServiceRegistration)
    $candidates = @($registrations | Where-Object { $_.Name -in @('denbar-stream','SunshineService') })
    $service = if ($candidates.Count -eq 1) { $candidates[0] }
    $services = if ($service) {
        [pscustomobject]@{name=$service.Name;display=$service.DisplayName;path=$service.PathName;state=$service.State;account=$service.StartName;mode=$service.StartMode;pid=$service.ProcessId}
    }
    $processes = @(Get-CimInstance Win32_Process -Filter "Name='denbar-stream.exe' OR Name='sunshine.exe' OR Name='sunshinesvc.exe'" -ErrorAction Stop |
        Where-Object { $_.ProcessId -ne $script:DenbarInstallerProcessId -and (-not $service -or $_.ProcessId -ne $service.ProcessId) } |
        ForEach-Object { [pscustomobject]@{path=$_.ExecutablePath;parent=$_.ParentProcessId;pid=$_.ProcessId;session=$_.SessionId} })
    $listeners = @()
    foreach ($entry in @((Get-NetTCPConnection -State Listen -ErrorAction Stop | Where-Object {$_.LocalPort -in @(($Port-5),$Port,($Port+1),($Port+21))})) + @((Get-NetUDPEndpoint -ErrorAction Stop | Where-Object {$_.LocalPort -in @(($Port+9),($Port+10),($Port+11))}))) {
        $process = Get-CimInstance Win32_Process -Filter ("ProcessId="+$entry.OwningProcess) -ErrorAction Stop
        $listeners += [pscustomobject]@{path=$process.ExecutablePath;parent=$process.ParentProcessId;pid=$entry.OwningProcess;port=$entry.LocalPort}
    }
    return @{service=$services;processes=$processes;listeners=$listeners;legacy=@($registrations | Where-Object { $_.Name -ne $service.Name })}
}
# Operational metadata may be inspected by the deployment operator. The service
# account and local administrators exclusively control credentials and backups.
function Get-DenbarPrivateReaders([string]$Path) {
    # sc.exe showsid denbar-instance; this service SID is independent of machine and domain.
    $instanceSid = 'S-1-5-80-1271156088-381130952-427989999-1908317318-240213649'
    if ($Path -match '(?:^|[\\/])backups(?:[\\/]|$)') { return }
    if ($Path -match '[\\/]config[\\/]denbar-management\.json$') { return $instanceSid }
    if ($Path -match '(?:^|[\\/])config(?:[\\/]|$)') { return }
    if ($Path -match '[\\/]deployment\.json$') { $instanceSid }
    $script:DenbarTrustedOperators
}
function Set-DenbarWindowsProtection([string]$Path,[bool]$Private,[bool]$Recurse=$true) {
    Get-DenbarPath $Path | Out-Null
    $root = Get-Item -LiteralPath $Path -Force
    $items = @($root)
    if ($root.PSIsContainer -and $Recurse) {
        # Inventory rejects a reparse directory before enumerating its children.
        Get-DenbarFiles $Path -MetadataOnly | Out-Null
        $items += @(Get-ChildItem -LiteralPath $Path -Recurse -Force)
    }
    foreach ($item in $items) {
        if (-not $item.PSIsContainer -and $item.LinkType -eq 'HardLink') { throw 'Cannot change permissions on a hard-linked file.' }
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Cannot protect a reparse point.' }
    }
    foreach ($item in $items) {
        $acl = if ($item.PSIsContainer) { [Security.AccessControl.DirectorySecurity]::new() } else { [Security.AccessControl.FileSecurity]::new() }
        $acl.SetAccessRuleProtection($true,$false)
        $acl.SetOwner([Security.Principal.SecurityIdentifier]::new('S-1-5-32-544'))
        $inherit = if($item.PSIsContainer){[Security.AccessControl.InheritanceFlags]'ContainerInherit,ObjectInherit'}else{[Security.AccessControl.InheritanceFlags]::None}
        foreach($sid in @('S-1-5-18','S-1-5-32-544')){$acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new([Security.Principal.SecurityIdentifier]::new($sid),'FullControl',$inherit,'None','Allow'))}
        $readers=if($Private){@(Get-DenbarPrivateReaders $item.FullName)}else{@('S-1-5-32-545')}
        foreach($reader in $readers){$acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new([Security.Principal.SecurityIdentifier]::new($reader),'ReadAndExecute',$inherit,'None','Allow'))}
        Set-Acl -LiteralPath $item.FullName -AclObject $acl -ErrorAction Stop
    }
    Test-DenbarWindowsProtection $Path $Private $Recurse
}
function Assert-DenbarAccessPolicy($Acl,[bool]$Private,$Operators,[bool]$AllowChildCreation,[string]$Path=$Acl.Path) {
    $trusted=@('S-1-5-18','S-1-5-32-544')
    try{$trusted+=([Security.Principal.NTAccount]::new('NT SERVICE','TrustedInstaller')).Translate([Security.Principal.SecurityIdentifier]).Value}catch{}
    $owner=$Acl.GetOwner([Security.Principal.SecurityIdentifier]).Value
    if($owner -notin $trusted){throw "Protected object has an untrusted owner. Path=[$Path] SID=[$owner]"}
    $mask=[int64][Security.AccessControl.FileSystemRights]'Write,Delete,DeleteSubdirectoriesAndFiles,ChangePermissions,TakeOwnership'
    $mask=$mask -bor 0x50000000
    if($AllowChildCreation){$mask=([int64][Security.AccessControl.FileSystemRights]'Delete,DeleteSubdirectoriesAndFiles,ChangePermissions,TakeOwnership') -bor 0x10000000}
    foreach($rule in $Acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])){
        if($rule.AccessControlType -ne 'Allow'){continue}
        if(-not $Private -and ($rule.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly)){continue}
        $sid=$rule.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value
        if($sid -in $trusted){continue}
        if($Private -and $sid -in @('S-1-1-0','S-1-5-11','S-1-5-32-545')){
            $reason='Private data permits broad account groups.'
        }elseif(([int64][int]$rule.FileSystemRights -band $mask) -ne 0){
            $reason='Non-administrator can modify or replace a protected object.'
        }elseif($Private -and $sid -notin $Operators){
            $reason='Private data has an unexpected reader.'
        }else{continue}
        throw "$reason Path=[$Path] SID=[$sid] Rights=[$($rule.FileSystemRights)] Inherited=[$($rule.IsInherited)]"
    }
}
function Test-DenbarWindowsAncestors([string]$Path) {
    $full=Get-DenbarPath $Path
    $programFiles=[IO.Path]::GetFullPath([Environment]::GetFolderPath('ProgramFiles')).TrimEnd('\')
    $programData=[IO.Path]::GetFullPath([Environment]::GetFolderPath('CommonApplicationData')).TrimEnd('\')
    $anchor=if($full -ieq $programFiles -or (Test-DenbarWithin $full $programFiles)){$programFiles}elseif($full -ieq $programData -or (Test-DenbarWithin $full $programData)){$programData}else{throw 'Protected deployment paths must stay under Program Files or ProgramData.'}
    $probe=$full
    while($probe.Length -ge $anchor.Length){
        if(Test-Path -LiteralPath $probe){
            $acl=Get-Acl -LiteralPath $probe -ErrorAction Stop
            # ProgramData permits creation of new children, but not replacement of existing protected children.
            Assert-DenbarAccessPolicy $acl $false @() ($probe -ieq $programData) $probe
        }
        if($probe -ieq $anchor){break};$probe=Split-Path $probe
    }
}
function Test-DenbarWindowsProtection([string]$Path,[bool]$Private,[bool]$Recurse=$true) {
    Get-DenbarPath $Path | Out-Null
    Test-DenbarWindowsAncestors $Path
    $items=@((Get-Item -LiteralPath $Path -Force))
    if($items[0].PSIsContainer -and $Recurse){
        Get-DenbarFiles $Path -MetadataOnly | Out-Null
        $items+=@(Get-ChildItem -LiteralPath $Path -Force -Recurse)
    }
    foreach($item in $items){
        $acl=Get-Acl -LiteralPath $item.FullName -ErrorAction Stop
        $readers = @($script:DenbarTrustedOperators) + @(Get-DenbarPrivateReaders $item.FullName)
        Assert-DenbarAccessPolicy $acl $Private $readers $false $item.FullName
    }
}
function Initialize-DenbarWindowsRoots([string]$Base,[string]$Data) {
    $programFiles=Get-DenbarPath ([Environment]::GetFolderPath('ProgramFiles'))
    if(-not(Test-DenbarWithin $Base $programFiles)){throw 'InstallBase must be a protected subdirectory of Program Files.'}
    foreach($path in @($Base,$Data)){
        Test-DenbarWindowsAncestors $path
        $missing=[Collections.Generic.List[string]]::new();$probe=$path
        while(-not(Test-Path -LiteralPath $probe)){$missing.Add($probe);$probe=Split-Path $probe}
        if($probe -ine $programFiles -and $probe -ine [Environment]::GetFolderPath('CommonApplicationData')){Test-DenbarWindowsProtection $probe $false $false}
        for($i=$missing.Count-1;$i -ge 0;$i--){
            [IO.Directory]::CreateDirectory($missing[$i])|Out-Null
            $owner=(Get-Acl -LiteralPath $missing[$i]).GetOwner([Security.Principal.SecurityIdentifier]).Value
            if($owner -notin @('S-1-5-18','S-1-5-32-544',[Security.Principal.WindowsIdentity]::GetCurrent().User.Value)){throw 'A new parent directory was created by another user.'}
            Set-DenbarWindowsProtection $missing[$i] ($path -eq $Data)
        }
        Test-DenbarWindowsProtection $path ($path -eq $Data) $false
    }
}
function Assert-DenbarWindowsService($State,[bool]$AbsentAllowed=$false) {
    $identity = Get-DenbarServiceIdentity $State
    $registrations = @(Get-DenbarWindowsServiceRegistration)
    if ($registrations.Count -gt 1) { throw 'Another streaming service is registered.' }
    $service = $registrations | Select-Object -First 1
    if(-not $service -and $AbsentAllowed){return $null}
    if(-not $service -or $service.Name -ne $identity.name -or $service.DisplayName -ne $identity.display -or $service.PathName -ine ('"'+$State.wrapper+'"') -or $service.StartName -ne 'LocalSystem' -or $service.StartMode -ne $identity.mode){throw 'Service is missing or no longer owned by this deployment.'}
    return $service
}
function Stop-DenbarWindowsService($State) {
    $service=Assert-DenbarWindowsService $State
    if($service.State -ne 'Stopped'){Stop-Service -Name $service.Name -ErrorAction Stop;(Get-Service -Name $service.Name).WaitForStatus('Stopped',[TimeSpan]::FromSeconds(35))}
    $deadline=[DateTime]::UtcNow.AddSeconds(15)
    do {
        $snapshot=Get-DenbarWindowsSnapshot (Get-DenbarConfiguration $State.configRoot -Preview).port
        $owned=@($snapshot.processes|Where-Object{$_.path -ieq (Join-Path $State.installRoot (Get-DenbarServiceIdentity $State).media)})
        if(-not $owned.Count -and -not @($snapshot.listeners).Count){return}
        if([DateTime]::UtcNow -gt $deadline){throw 'Child process or streaming ports did not stop; configuration was not overwritten.'}
        Start-Sleep -Milliseconds 250
    }while($true)
}
function Wait-DenbarWindowsService($State) {
    Initialize-DenbarNative
    $session=[DenbarServiceNative]::WTSGetActiveConsoleSessionId()
    if($session -eq [uint32]::MaxValue){throw 'Log in to an interactive Windows desktop before starting capture.'}
    $deadline=[DateTime]::UtcNow.AddSeconds(60)
    do {
        $service=Assert-DenbarWindowsService $State
        $media = (Get-DenbarServiceIdentity $State).media
        $children=@(Get-CimInstance Win32_Process -Filter "Name='$media'" -ErrorAction Stop|Where-Object{$_.ParentProcessId -eq $service.ProcessId -and $_.ExecutablePath -ieq (Join-Path $State.installRoot (Get-DenbarServiceIdentity $State).media)})
        $ports=@(Get-NetTCPConnection -State Listen -ErrorAction Stop|Where-Object{$_.LocalPort -in @(($State.basePort-5),$State.basePort,($State.basePort+1),($State.basePort+21))})
        $ready=$children.Count -eq 1 -and @($ports | Where-Object {$_.OwningProcess -eq $children[0].ProcessId} | Select-Object -ExpandProperty LocalPort -Unique).Count -eq 4
        if($ready){
            if($children[0].SessionId -ne $session -or [DenbarServiceNative]::Integrity($children[0].ProcessId) -lt 16384 -or -not [DenbarServiceNative]::IsSystem($children[0].ProcessId)){throw 'Capture process lacks LocalSystem identity, System integrity or the active console session.'}
            return
        }
        if([DateTime]::UtcNow -gt $deadline){throw 'Service child/ports did not become ready. Retained logs describe hardware or configuration failures.'}
        Start-Sleep -Milliseconds 500
    }while($true)
}
function Set-DenbarWindowsService($State) {
    Initialize-DenbarNative
    $identity = Get-DenbarServiceIdentity $State
    $registrations = @(Get-DenbarWindowsServiceRegistration)
    if ($registrations.Count -gt 1) { throw 'Another streaming service is registered.' }
    $current = $registrations | Select-Object -First 1
    if ($current) {
        if ($current.Name -ne $identity.name -or $current.DisplayName -ne $identity.display -or $current.PathName -notin $script:DenbarAllowedServicePaths -or $current.StartName -ne 'LocalSystem' -or $current.StartMode -ne $identity.mode -or $current.State -ne 'Stopped') { throw 'Cannot reconfigure an unowned or non-stopped service.' }
        $startType = if ($identity.mode -eq 'Auto') { 2 } else { 3 }
        [DenbarServiceNative]::Configure($identity.name,$identity.display,$State.wrapper,$startType,$false)
    } else {
        $startType = if ($identity.mode -eq 'Auto') { 'Automatic' } else { 'Manual' }
        New-Service -Name $identity.name -BinaryPathName ('"'+$State.wrapper+'"') -DisplayName $identity.display -StartupType $startType -ErrorAction Stop | Out-Null
    }
    Assert-DenbarWindowsService $State|Out-Null
}
# Shared contract for managed rules, MSI field verification, and rollback of legacy deployments.
function Get-DenbarWindowsRuleSpecs($State) {
    $specs = @(
        @{Protocol='TCP';LocalPort=@(($State.basePort-5),$State.basePort,($State.basePort+21));Profile='Private';RemoteAddress='LocalSubnet';Action='Allow'},
        @{Protocol='UDP';LocalPort=@(($State.basePort+9),($State.basePort+10),($State.basePort+11));Profile='Private';RemoteAddress='LocalSubnet';Action='Allow'}
    )
    if ($State.schemaVersion -eq 2) {
        # Routed clients are authorized per lease by the upstream network ACL.
        foreach ($mediaRule in $specs) { $mediaRule.Profile='Any'; $mediaRule.RemoteAddress='Any' }
        # Keep loopback available for denbar-instance on every firewall profile.
        $remote = @('0.0.0.0-126.255.255.255','128.0.0.0-255.255.255.255','::2-ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff')
        $specs += @{Protocol='TCP';LocalPort=($State.basePort+1);Profile='Any';RemoteAddress=$remote;Action='Block'}
    }
    return $specs
}
function Set-DenbarWindowsRules($State,[bool]$Remove,[bool]$Synchronize=$false) {
    $exe=Join-Path $State.installRoot (Get-DenbarServiceIdentity $State).media
    $specs = @(Get-DenbarWindowsRuleSpecs $State)
    if ($State.rules.Count -ne $specs.Count) { throw 'Incomplete managed firewall rule record.' }
    for ($i=0; $i -lt $specs.Count; $i++) {
        $ruleSpec = $specs[$i]
        $existing=@(Get-NetFirewallRule -ErrorAction Stop|Where-Object{$_.Name -eq $State.rules[$i]})
        if($existing.Count -gt 1){throw 'Multiple firewall rules match the managed rule name.'}
        if($existing.Count -eq 1){
            $program=@(Get-NetFirewallApplicationFilter -AssociatedNetFirewallRule $existing[0] -ErrorAction Stop)
            if($program.Count -ne 1 -or $program[0].Program -ine $exe){throw 'A firewall rule name belongs to another program.'}
            if($Remove){Remove-NetFirewallRule -Name $State.rules[$i] -ErrorAction Stop}
            elseif($Synchronize){Set-NetFirewallRule -Name $State.rules[$i] -Enabled True -Direction Inbound -Program $exe @ruleSpec -ErrorAction Stop|Out-Null}
            else{throw 'New managed firewall rule already exists.'}
        }elseif(-not $Remove){
            New-NetFirewallRule -Name $State.rules[$i] -DisplayName $State.rules[$i] -Direction Inbound -Program $exe @ruleSpec -ErrorAction Stop|Out-Null
        }
    }
}
function New-DenbarWindowsBackend($States,[int]$Port=47989,[string]$OperatorSid='',$RetainedRecord) {
    $script:DenbarServicePort=$Port
    $script:DenbarOperatorSid=if($OperatorSid){[Security.Principal.SecurityIdentifier]::new($OperatorSid).Value}else{[Security.Principal.WindowsIdentity]::GetCurrent().User.Value}
    $readableRecords = @($States) + @($RetainedRecord)
    $operators=@($script:DenbarOperatorSid,[Security.Principal.WindowsIdentity]::GetCurrent().User.Value)+@($readableRecords|Where-Object{$_}|ForEach-Object{@($_.operatorSid)+@($_.operators)})
    $script:DenbarTrustedOperators=@($operators|Where-Object{$_}|Select-Object -Unique)
    foreach($sid in $script:DenbarTrustedOperators){
        [Security.Principal.SecurityIdentifier]::new([string]$sid)|Out-Null
        if($sid -in @('S-1-1-0','S-1-5-11','S-1-5-32-545')){throw 'Broad account groups cannot be deployment operators.'}
    }
    $script:DenbarAllowedServicePaths=@($States|Where-Object{$_}|ForEach-Object{'"'+$_.wrapper+'"'})
    return @{
        operatorSid=$script:DenbarOperatorSid
        trustedOperators=$script:DenbarTrustedOperators
        Snapshot={Get-DenbarWindowsSnapshot $script:DenbarServicePort}
        Protect={param($Path,$Private,[bool]$Recurse=$true) Set-DenbarWindowsProtection $Path $Private $Recurse}
        ValidatePrivate={param($Path,[bool]$Recurse=$true) Test-DenbarWindowsProtection $Path $true $Recurse}
        Stop={param($State) Stop-DenbarWindowsService $State}
        Configure={param($State) Set-DenbarWindowsService $State}
        Start={param($State) $s=Assert-DenbarWindowsService $State;if($s.State -ne 'Running'){Start-Service -Name $s.Name -ErrorAction Stop}}
        Wait={param($State) Wait-DenbarWindowsService $State}
        Remove={param($State) Assert-DenbarWindowsService $State|Out-Null;Initialize-DenbarNative;$identity=Get-DenbarServiceIdentity $State;[DenbarServiceNative]::Configure($identity.name,$identity.display,$State.wrapper,3,$true)}
        RulesAdd={param($State) Set-DenbarWindowsRules $State $false}
        RulesRemove={param($State) Set-DenbarWindowsRules $State $true}
        RulesSync={param($State) Set-DenbarWindowsRules $State $false $true}
    }
}
