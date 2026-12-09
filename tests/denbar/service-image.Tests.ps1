<# .SYNOPSIS Exercise the managed streaming image in a disposable configuration directory. #>
$ErrorActionPreference = 'Stop'
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
. (Join-Path $repository 'tools/denbar/service-core.ps1')
. (Join-Path $repository 'tools/denbar/service-runtime.ps1')
$module = Join-Path $repository 'tools/denbar/service-image.ps1'
if (Test-Path -LiteralPath $module) { . $module }
function Assert([bool]$Condition,[string]$Message) { if (-not $Condition) { throw $Message } }
function Reject([scriptblock]$Operation,[string]$Message) {
    try { & $Operation } catch { return }
    throw $Message
}
Assert ([bool](Get-Command Set-DenbarServiceImage -ErrorAction SilentlyContinue)) 'Missing managed image configuration entry point.'
$root = Join-Path ([IO.Path]::GetTempPath()) ('denbar-image-' + [guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($root) | Out-Null
try {
    $appsPath = Join-Path $root 'apps.json'
    $confPath = Join-Path $root 'sunshine.conf'
    $profilePath = Join-Path $root 'denbar-profiles.json'
    $programFiles = [Environment]::GetFolderPath('ProgramFiles')
    $defaultLauncher = Join-Path $programFiles 'denbar-instance\denbar-launcher.exe'
    Assert (-not (Test-DenbarServiceImage $root)) 'A fresh directory must need configuration.'
    Set-DenbarServiceImage $root
    Assert (Test-DenbarServiceImage $root) 'The generated image must pass preflight.'
    $apps = Read-DenbarJson $appsPath
    $entry = $apps.apps[0]
    Assert ($apps.apps.Count -eq 2 -and $entry.name -ceq [regex]::Unescape('\u4e91\u6e38\u620f')) 'The local catalog must contain the game launcher and the cloud desktop.'
    Assert ($entry.cmd -ceq ('"'+$defaultLauncher+'"') -and $entry.elevated -is [bool] -and !$entry.elevated) 'The entry must launch the fixed binary as the desktop user.'
    Assert ($entry.'exclude-global-prep-cmd' -and !$entry.'auto-detach') 'A failed launcher cannot become a detached desktop session or inherit arbitrary prep commands.'
    Assert ($entry.'allow-client-quit' -is [bool] -and !$entry.'allow-client-quit') 'Only the local controller can terminate the running game.'
    $packaged = Read-DenbarJson (Join-Path $repository 'src_assets/windows/assets/apps.json')
    Assert ($packaged.apps.Count -eq 2 -and $packaged.apps[0].name -ceq $entry.name -and
        $packaged.apps[0].cmd.Replace('$(ProgramFiles)', $programFiles) -ceq $entry.cmd -and !$packaged.apps[0].elevated) 'Portable and managed app identities must agree.'
    foreach ($desktop in @($apps.apps[1],$packaged.apps[1])) {
        Assert ($desktop.name -ceq [regex]::Unescape('\u4e91\u684c\u9762')) 'The desktop uses its registered name in every installation.'
        Assert (!(@('cmd','prep-cmd','detached') | Where-Object { $_ -in $desktop.PSObject.Properties.Name })) 'A cloud desktop cannot run external commands.'
        Assert ($desktop.elevated -is [bool] -and !$desktop.elevated -and $desktop.'exclude-global-prep-cmd' -eq $true -and
            $desktop.'allow-client-quit' -is [bool] -and !$desktop.'allow-client-quit') 'The desktop must use the game user, skip global commands and retain instance-controlled cleanup.'
    }
    [IO.File]::WriteAllText($appsPath,([ordered]@{env=@{};apps=@($entry)} | ConvertTo-Json -Depth 6))
    Assert (!(Test-DenbarServiceImage $root)) 'A previous single-entry image requires a refresh.'
    Set-DenbarServiceImage $root
    Assert ((Read-DenbarJson $appsPath).apps.Count -eq 2 -and (Test-DenbarServiceImage $root)) 'Refreshing the existing image installs both registered entries.'
    $source = [IO.File]::ReadAllText($confPath)
    foreach ($setting in @('origin_web_ui_allowed = pc','wan_encryption_mode = 2','lan_encryption_mode = 2','upnp = disabled','dd_configuration_option = disabled','file_apps = apps.json','encoder = nvenc','capture = ddx','require_registered_app = enabled')) {
        Assert ($source.Contains($setting)) ('Missing managed setting '+$setting)
    }
    $collection = Read-DenbarJson $profilePath
    $profile = $collection.profiles[0]
    Assert ($profile.encoder -eq 'nvenc' -and $profile.requireHardware -and $profile.allowExperimental) 'Pilot must require NVIDIA hardware and permit unqualified trials.'
    Assert ($profile.allowedModes.Count -eq 4) 'Both sizes need HEVC and H.264 candidates.'
    foreach ($codec in @('hevc','h264')) {
        foreach ($size in @(@(2560,1440,300),@(3840,2160,60))) {
            $matches = @($profile.allowedModes | Where-Object {$_.codec -eq $codec -and $_.width -eq $size[0] -and $_.height -eq $size[1] -and $_.fps -eq $size[2]})
            Assert ($matches.Count -eq 1 -and $matches[0].maxBitrateKbps -eq 150000 -and $matches[0].qualification -eq 'Experimental' -and !$matches[0].qualificationId) 'Every initial target must be explicitly experimental.'
        }
    }
    $customLauncher = Join-Path $programFiles 'Denbar Test\denbar-launcher.exe'
    $retained = Join-Path $root 'sunshine_state.json'
    [IO.File]::WriteAllText($retained,'private retained state')
    [IO.File]::WriteAllText($confPath,"# owner comment`r`nport = 48200`r`nlan_encryption_mode = 0`r`nlan_encryption_mode = 1`r`nflags = 0p12`r`naudio_sink = FixedEndpoint`r`n")
    [IO.File]::WriteAllText($appsPath,'{"env":{},"apps":[{"name":"Desktop"}]}')
    $profile.allowedModes[0].qualification = 'Verified'
    $profile.allowedModes[0].qualificationId = 'measured-on-this-host'
    $profile.allowedModes[0].maxBitrateKbps = 120000
    $profile.adapterName = 'RTX host'
    $profile.outputId = 'display-1'
    $profile.allowExperimental = $false
    $lowerMode = [ordered]@{codec='hevc'; width=2560; height=1440; fps=144; maxBitrateKbps=95000; qualification='Verified'; qualificationId='lower-tier-evidence'}
    $profile.allowedModes = @($profile.allowedModes[0],$lowerMode)
    [IO.File]::WriteAllText($profilePath,($collection | ConvertTo-Json -Depth 10))
    Assert (-not (Test-DenbarServiceImage $root $customLauncher)) 'Preflight must detect drift without writing.'
    Set-DenbarServiceImage $root $customLauncher
    Assert (Test-DenbarServiceImage $root $customLauncher) 'Upgrade must converge.'
    $updated = Read-DenbarJson $profilePath
    $active = $updated.profiles[0]
    Assert ($active.adapterName -eq 'RTX host' -and $active.outputId -eq 'display-1' -and !$active.allowExperimental -and $active.allowedModes.Count -eq 5) 'Machine binding, other modes and the operator eligibility policy must survive migration.'
    Assert (@($active.allowedModes | Where-Object {$_.fps -eq 144 -and $_.qualificationId -eq 'lower-tier-evidence'}).Count -eq 1) 'Keep the previously qualified reconnect mode and evidence.'
    Assert ($active.allowedModes[0].qualificationId -eq 'measured-on-this-host' -and $active.allowedModes[0].maxBitrateKbps -eq 120000) 'Retain verified limits and evidence for the same hardware and media tuple.'
    $changed = [IO.File]::ReadAllText($confPath)
    Assert ($changed.Contains('port = 48200') -and $changed.Contains('# owner comment') -and $changed.Contains('audio_sink = FixedEndpoint') -and $changed.Contains('flags = 2') -and !$changed.Contains('flags = 0p1')) 'Retain unrelated options and remove conflicting switches.'
    Assert ([IO.File]::ReadAllText($retained) -ceq 'private retained state') 'Identity and pairing state must remain byte-identical.'
    $hashes = @($appsPath,$profilePath,$confPath | ForEach-Object { Get-DenbarSha256 $_ })
    Set-DenbarServiceImage $root $customLauncher
    Assert (($hashes -join ',') -ceq (@($appsPath,$profilePath,$confPath | ForEach-Object { Get-DenbarSha256 $_ }) -join ',')) 'A repeat must preserve all bytes and the active revision.'
    foreach ($invalid in @((Join-Path $root 'denbar-launcher.exe'), (Join-Path $programFiles 'other.exe'), (Join-Path $programFiles '$(TEMP)\denbar-launcher.exe'), 'C:denbar-launcher.exe')) {
        Reject { Set-DenbarServiceImage $root $invalid } 'Unsafe launcher accepted.'
    }
    [IO.File]::WriteAllText(($profilePath+'.journal'),'transaction')
    Reject { Set-DenbarServiceImage $root } 'A pending profile transaction cannot be overwritten.'
    Assert ([IO.File]::ReadAllText($appsPath).Contains('Denbar Test')) 'Failed validation must precede all configuration writes.'
    [IO.File]::Delete(($profilePath+'.journal'))
    $displayState = Join-Path $root 'display_device.state'
    [IO.File]::WriteAllText($displayState,'previously saved display settings')
    Assert (!(Test-DenbarServiceImage $root $customLauncher)) 'A pending legacy display restore cannot pass the image check.'
    Reject { Set-DenbarServiceImage $root $customLauncher } 'The media process must not replay a saved display layout owned by the previous installation.'
    Assert ([IO.File]::ReadAllText($displayState) -ceq 'previously saved display settings') 'Retain the recovery record for its owner.'
    [IO.File]::WriteAllText($displayState,'')
    Assert (Test-DenbarServiceImage $root $customLauncher) 'An empty record has no display settings to restore.'
    [IO.File]::WriteAllText($confPath,"file_state = apps.json`r`n")
    Reject { Set-DenbarServiceImage $root } 'Migration must reject an application path that would overwrite paired-client state.'
    [IO.File]::WriteAllText($confPath,"flags = [0,`r`np]`r`n")
    Reject { Set-DenbarServiceImage $root } 'Scalar policy overrides must not leave list fragments in the effective configuration.'
    [IO.File]::WriteAllText($confPath,$changed)
    $active.encoder = 'quicksync'
    $active.adapterName = 'Intel example'
    $active.allowedModes = @($lowerMode)
    $originalProfile = $active | ConvertTo-Json -Depth 12 -Compress
    [IO.File]::WriteAllText($profilePath,($updated | ConvertTo-Json -Depth 12))
    Set-DenbarServiceImage $root $customLauncher
    $migrated = Read-DenbarJson $profilePath
    Assert ($migrated.profiles.Count -eq 2 -and $migrated.activeProfileId -cne $active.id) 'Preserve the other hardware policy under its original name.'
    Assert (($migrated.profiles[0] | ConvertTo-Json -Depth 12 -Compress) -ceq $originalProfile) 'Do not transfer, rewrite or discard evidence for a different encoder.'
    Assert ($migrated.profiles[1].adapterName -ne $active.adapterName -and @($migrated.profiles[1].allowedModes | Where-Object {$_.qualification -eq 'Verified'}).Count -eq 0) 'The fresh NVENC policy cannot use Intel hardware identity or evidence.'
    [IO.File]::WriteAllText($profilePath,'invalid')
    Reject { Set-DenbarServiceImage $root } 'An unreadable existing profile cannot be silently discarded.'
    Write-Output 'Service image regressions passed.'
} finally {
    if ([IO.Path]::GetDirectoryName($root) -ne [IO.Path]::GetTempPath().TrimEnd('\') -or [IO.Path]::GetFileName($root) -notmatch '^denbar-image-[0-9a-f]{32}$') { throw 'Unexpected fixture cleanup path.' }
    Remove-Item -LiteralPath $root -Recurse -Force
}
