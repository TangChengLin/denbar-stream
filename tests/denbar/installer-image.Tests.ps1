<# .SYNOPSIS Exercise the native installer config migration without touching SCM, PATH or the firewall. #>
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
. (Join-Path $repo 'tools/denbar/service-core.ps1')
. (Join-Path $repo 'tools/denbar/service-runtime.ps1')
. (Join-Path $repo 'src_assets/windows/misc/sunshine-setup-process.ps1')
function Assert([bool]$Condition,[string]$Message) { if (!$Condition) { throw $Message } }
Assert ([bool](Get-Command Initialize-DenbarInstallerImage -ErrorAction SilentlyContinue)) 'Missing protected installer image migration.'
$fixture = Join-Path ([IO.Path]::GetTempPath()) ('denbar-installer-' + [guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($fixture) | Out-Null
$script:protectedPaths = [Collections.Generic.List[string]]::new()
function Set-DenbarWindowsProtection([string]$Path,[bool]$Private,[bool]$Recurse=$true) {
    Assert $Private 'Migrated files and their backups must use private ACLs.'
    $script:protectedPaths.Add($Path)
}
try {
    $legacy = '{"env":{},"apps":[{"name":"Old Game"}]}'
    [IO.File]::WriteAllText((Join-Path $fixture 'apps.json'),$legacy)
    [IO.File]::WriteAllText((Join-Path $fixture 'sunshine.conf'),"port = 48200")
    [IO.File]::WriteAllText((Join-Path $fixture 'sunshine_state.json'),'retained identity')
    [IO.File]::WriteAllText((Join-Path $fixture 'fault.log'),'prior diagnostics')
    $port = Initialize-DenbarInstallerImage $fixture
    Assert ($port -eq 48200) 'Use the retained base port for all native installer firewall rules.'
    $config = Join-Path $fixture 'config'
    Assert (Test-DenbarServiceImage $config) 'Native installer must generate the same cloud image as the ZIP.'
    Assert ([IO.File]::ReadAllText((Join-Path $config 'sunshine_state.json')) -ceq 'retained identity') 'Keep the local identity.'
    Assert ([IO.File]::ReadAllText((Join-Path $fixture 'fault.log')) -ceq 'prior diagnostics') 'Keep logs and evidence.'
    $backups = @(Get-ChildItem -LiteralPath (Join-Path $fixture 'backups') -Directory)
    Assert ($backups.Count -eq 1 -and [IO.File]::ReadAllText((Join-Path $backups[0].FullName 'apps.json')) -ceq $legacy) 'Preserve the original image files before replacing them.'
    Initialize-DenbarInstallerImage $fixture | Out-Null
    Assert (@(Get-ChildItem -LiteralPath (Join-Path $fixture 'backups') -Directory).Count -eq 1) 'Repairing an unchanged image must be idempotent.'
    Assert ($script:protectedPaths.Contains($config)) 'Protect the config before installing credentials.'
    $requiredStep = Join-Path $fixture 'required.bat'
    $failed = $false
    try { Invoke-DenbarSetupStep $requiredStep } catch { $failed = $true }
    Assert $failed 'A missing required installer component must fail setup.'
    [IO.File]::WriteAllText($requiredStep,'@exit /b 0')
    function Invoke-ScriptIfExist { return 7 }
    $failed = $false
    try { Invoke-DenbarSetupStep $requiredStep } catch { $failed = $true }
    Assert $failed 'A native step failure must propagate to the installer.'

    # Run the shipped native entry point against a fake SCM backend, preserving
    # its real package paths, action branching, and rollback cleanup order.
    $scripts = Join-Path $fixture 'scripts'
    $helpers = Join-Path $fixture 'tools/denbar'
    [IO.Directory]::CreateDirectory($scripts) | Out-Null
    [IO.Directory]::CreateDirectory($helpers) | Out-Null
    $entry = Join-Path $scripts 'manage-service.ps1'
    [IO.File]::Copy((Join-Path $repo 'src_assets/windows/misc/service/manage-service.ps1'),$entry)
    [IO.File]::WriteAllText((Join-Path $fixture 'tools/sunshinesvc.exe'),'test wrapper')
    [IO.File]::WriteAllText((Join-Path $fixture 'denbar-stream.exe'),'test media')
    [IO.File]::WriteAllText((Join-Path $scripts 'set-firewall-rules.ps1'),'param($Action) $global:installerModel.events.Add("firewall-$Action")')
    [IO.File]::WriteAllText((Join-Path $helpers 'service-core.ps1'),'function Get-DenbarConfiguration { return @{port=47989} }')
    $fakeBackend = @'
function Test-DenbarWindowsAncestors {}
function Assert-DenbarWindowsService { return $global:installerModel.service }
function New-DenbarWindowsBackend {
    return @{
        Configure = {$global:installerModel.events.Add('configure'); $global:installerModel.service=@{State='Stopped'}}
        Start = {$global:installerModel.events.Add('start'); $global:installerModel.service.State='Running'}
        Wait = {$global:installerModel.events.Add('wait'); if ($global:installerModel.fail) { throw 'fixture failure' }}
        Stop = {$global:installerModel.events.Add('stop'); $global:installerModel.service.State='Stopped'}
        Remove = {$global:installerModel.events.Add('remove'); $global:installerModel.service=$null}
    }
}
'@
    [IO.File]::WriteAllText((Join-Path $helpers 'service-runtime.ps1'),$fakeBackend)
    $global:installerModel = @{service=$null; fail=$true; events=[Collections.Generic.List[string]]::new()}
    try { & $entry -Action Install } catch { }
    Assert (($global:installerModel.events -join ',') -ceq 'configure,start,wait,stop,remove') 'A failed fresh startup must remove its candidate registration.'
    $global:installerModel.events.Clear()
    $global:installerModel.service = @{State='Stopped'}
    try { & $entry -Action Install } catch { }
    Assert (($global:installerModel.events -join ',') -ceq 'configure,start,wait,stop') 'A failed upgrade must preserve the drained host registration.'
    $global:installerModel.fail = $false
    & $entry -Action Install
    $global:installerModel.events.Clear()
    & $entry -Action RollbackUpgrade
    Assert (($global:installerModel.events -join ',') -ceq 'stop') 'MSI upgrade rollback must stop the candidate before restoring the prior files.'
    & $entry -Action RollbackFresh
    Assert (($global:installerModel.events -join ',') -ceq 'stop,remove,firewall-Remove') 'MSI fresh rollback must remove only its candidate service and rules.'
    $earlyCheck = Join-Path $scripts 'install-preflight.ps1'
    [IO.File]::Copy((Join-Path $repo 'src_assets/windows/misc/service/install-preflight.ps1'),$earlyCheck)
    [IO.File]::WriteAllText((Join-Path $scripts 'service-core.ps1'),'function Test-DenbarWithin($Child,$Parent) { return $Child.StartsWith($Parent+"\",[StringComparison]::OrdinalIgnoreCase) }')
    [IO.File]::WriteAllText((Join-Path $scripts 'service-runtime.ps1'),'function Test-DenbarWindowsAncestors {}; function Test-DenbarWindowsProtection {}; function Get-DenbarWindowsServiceRegistration { $global:installerModel.registration }')
    $installRoot = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'denbar-setup-regression'
    $global:installerModel.registration = @{Name='denbar-stream'; DisplayName='denbar-stream'; StartName='LocalSystem'; PathName=('"'+(Join-Path $installRoot 'tools\sunshinesvc.exe')+'"'); State='Running'}
    $failed = $false
    try { & $earlyCheck $installRoot } catch { $failed = $true }
    Assert $failed 'The early check must reject replacing a live installation.'
    $global:installerModel.registration.State = 'Stopped'
    & $earlyCheck $installRoot
    $global:installerModel.registration.Name = 'SunshineService'
    $failed = $false
    try { & $earlyCheck $installRoot } catch { $failed = $true }
    Assert $failed 'An unrelated stopped upstream service must remain untouched.'
    # The MSI uses the package's embedded functions even when files already
    # exist in the installation directory.
    [IO.File]::WriteAllText((Join-Path $scripts 'service-core.ps1'),"throw 'Untrusted target helper ran.'")
    function Get-DenbarWindowsServiceRegistration { $global:installerModel.registration }
    function Test-DenbarWindowsAncestors {}
    function Test-DenbarWindowsProtection {}
    $global:installerModel.registration.Name = 'denbar-stream'
    $global:installerModel.registration.State = 'Running'
    & $earlyCheck $installRoot -HelpersLoaded -AllowRunning
    $failed = $false
    try { & $earlyCheck $installRoot -HelpersLoaded } catch { $failed = $_.Exception.Message -like '*Drain*' }
    Assert $failed 'Only removal can proceed with a running service belonging to this installation.'
    $failed = $false
    try { & $earlyCheck $fixture -HelpersLoaded -AllowRunning } catch { $failed = $_.Exception.Message -like '*Program Files*' }
    Assert $failed 'Uninstall must still reject a user-writable target.'
    Write-Output 'Native installer image regressions passed.'
} finally {
    if ([IO.Path]::GetDirectoryName($fixture) -ne [IO.Path]::GetTempPath().TrimEnd('\') -or [IO.Path]::GetFileName($fixture) -notmatch '^denbar-installer-[0-9a-f]{32}$') { throw 'Unexpected test directory.' }
    Remove-Item -LiteralPath $fixture -Recurse -Force
}
