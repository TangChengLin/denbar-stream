<# .SYNOPSIS Exercise the standalone installer handoff without changing any service or firewall rules. #>
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
. (Join-Path $repo 'tools/denbar/service-core.ps1')
. (Join-Path $repo 'tools/denbar/service-runtime.ps1')
function Assert([bool]$Value,[string]$Message) { if (!$Value) { throw $Message } }
$fixture = Join-Path ([IO.Path]::GetTempPath()) ('denbar-one-' + [guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($fixture) | Out-Null
try {
    $time = [datetime]::UtcNow
    $script:selfProcess = @{ParentProcessId=12; CreationDate=$time}
    $script:parentProcess = @{ProcessId=12;CreationDate=$time.AddSeconds(-10);ExecutablePath='C:\download\denbar-stream.exe'}
    $script:parentMarker = 'DenbarManagedInstaller'
    function Get-CimInstance($ClassName,$Filter,$ErrorAction) {
        if ($Filter -eq "ProcessId=$PID") { return $script:selfProcess }
        if ($Filter -eq 'ProcessId=12') { return $script:parentProcess }
        if ($ClassName -eq 'Win32_Service') { return }
        @($script:parentProcess,@{ProcessId=25;ExecutablePath='D:\portable\denbar-stream.exe'})
    }
    function Get-Item($LiteralPath,$ErrorAction) { return @{VersionInfo=@{InternalName=$script:parentMarker}} }
    function Get-NetTCPConnection { @() }
    function Get-NetUDPEndpoint { @() }
    $script:DenbarInstallerProcessId = Get-DenbarInstallerParentId
    Assert ($script:DenbarInstallerProcessId -eq 12) 'The standalone entry must recognize its installer parent.'
    $snapshot = Get-DenbarWindowsSnapshot
    Assert (@($snapshot.processes).Count -eq 1 -and $snapshot.processes[0].pid -eq 25) 'A separate media executable must still conflict.'
    $script:parentMarker = 'denbar-stream'
    $rejected = $false
    try { Get-DenbarInstallerParentId | Out-Null } catch { $rejected = $true }
    Assert $rejected 'A process named denbar-stream.exe without the installer identity must not be excluded.'
    $script:parentMarker = 'DenbarManagedInstaller'
    $script:parentProcess.CreationDate = $time.AddSeconds(1)
    $rejected = $false
    try { Get-DenbarInstallerParentId | Out-Null } catch { $rejected = $true }
    Assert $rejected 'A recycled parent PID must not be excluded.'
    Remove-Item Function:\Get-Item

    $source = Join-Path $fixture 'source'
    $scripts = Join-Path $source 'release/tools/denbar'
    [IO.Directory]::CreateDirectory($scripts) | Out-Null
    $testService = @'
param($Action,$PackageRoot,$ConfigSource,[switch]$AllowStop,[switch]$NoElevation,[switch]$FromSingleFileInstaller)
if (!$FromSingleFileInstaller -or !$NoElevation -or !(Test-Path -LiteralPath "$PackageRoot/denbar-package.json")) { exit 1 }
if ($Action -eq 'Recover') { '{"success":false,"error":"injected recovery error"}'; exit 1 }
if ($Action -eq 'Install') {
    . (Join-Path $PSScriptRoot 'service-runtime.ps1')
    Initialize-DenbarNative
}
@{success=$true;kind=("$Action/$([bool]$AllowStop)/$ConfigSource")} | ConvertTo-Json
exit 0
'@
    [IO.File]::WriteAllText((Join-Path $scripts 'service.ps1'),$testService)
    [IO.File]::Copy((Join-Path $repo 'tools/denbar/service-runtime.ps1'),(Join-Path $scripts 'service-runtime.ps1'))
    [IO.File]::WriteAllText((Join-Path $source 'release/denbar-package.json'),'{}')
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = Join-Path $fixture 'fixture.zip'
    [IO.Compression.ZipFile]::CreateFromDirectory($source,$zip)
    $digest = Get-DenbarSha256 $zip
    $bootstrap = Join-Path $repo 'cmake/packaging/managed_installer/install-payload.ps1'
    foreach ($case in @(@('Install',$false,0),@('Rollback',$true,0),@('Recover',$false,1))) {
        $work = Join-Path $fixture $case[0]
        [IO.Directory]::CreateDirectory($work) | Out-Null
        [IO.File]::Copy($zip,(Join-Path $work 'payload.zip'))
        if ($case[0] -eq 'Install') {
            # Reproduce the original NSIS layout with a native System.dll beside the payload.
            [IO.File]::Copy((Join-Path ([Environment]::SystemDirectory) 'version.dll'),(Join-Path $work 'System.dll'))
            $winPS = Join-Path ([Environment]::SystemDirectory) 'WindowsPowerShell/v1.0/powershell.exe'
            Push-Location -LiteralPath $work
            try {
                & $winPS -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $bootstrap -WorkingDirectory $work -ExpectedSha256 $digest -Action Install -ConfigSource "C:\prior config"
            } finally { Pop-Location }
        } else {
            Push-Location -LiteralPath $fixture
            try {
                $initialDirectory = [Environment]::CurrentDirectory
                & $bootstrap -WorkingDirectory $case[0] -ExpectedSha256 $digest -Action $case[0] -AllowStop:($case[1]) -ConfigSource "C:\prior config"
                Assert ([Environment]::CurrentDirectory -eq $initialDirectory) 'Restore the caller process working directory on success and failure.'
            } finally { Pop-Location }
        }
        $message = [IO.File]::ReadAllText((Join-Path $work 'result.txt'))
        Assert ($LASTEXITCODE -eq $case[2]) "Propagate the managed script result for $($case[0]): $message"
        if ($case[2]) { Assert ($message -like '*injected recovery error*') 'Show the actual failure.' }
        else { Assert ($message -like ("*{0}/{1}/C:\prior config*" -f $case[0],$case[1])) 'Pass only the requested action and stop permission.' }
    }
    $work = Join-Path $fixture 'damaged'
    [IO.Directory]::CreateDirectory($work) | Out-Null
    [IO.File]::Copy($zip,(Join-Path $work 'payload.zip'))
    & $bootstrap -WorkingDirectory $work -ExpectedSha256 ('a'*64)
    Assert ($LASTEXITCODE -ne 0 -and !(Test-Path -LiteralPath (Join-Path $work 'payload'))) 'Reject altered embedded ZIP before extraction.'
    Write-Output 'Single-file installer regressions passed.'
} finally {
    if ([IO.Path]::GetDirectoryName($fixture) -ne [IO.Path]::GetTempPath().TrimEnd('\') -or [IO.Path]::GetFileName($fixture) -notmatch '^denbar-one-[0-9a-f]{32}$') { throw 'Unexpected fixture directory.' }
    Remove-Item -LiteralPath $fixture -Recurse -Force
}
