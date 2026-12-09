<# .SYNOPSIS Materialize the managed Windows streaming image in a staged configuration directory. #>

# Only these scalar options belong to the streaming image. Audio, network port,
# credentials and other machine-specific settings remain in the source configuration.
$script:DenbarImageSettings = [ordered]@{
    origin_web_ui_allowed = 'pc'
    wan_encryption_mode = '2'
    lan_encryption_mode = '2'
    upnp = 'disabled'
    file_apps = 'apps.json'
    require_registered_app = 'enabled'
    capture = 'ddx'
    encoder = 'nvenc'
    dd_configuration_option = 'disabled'
    nvenc_vbv_increase = '0'
}

## @brief Resolve the separately installed launcher within an administrator-owned subtree.
# @param LauncherPath Optional absolute launcher path under Program Files.
# @return Validated absolute path, including when the launcher package will be installed later.
function Resolve-DenbarImageLauncher([string]$LauncherPath) {
    $programFiles = [Environment]::GetFolderPath('ProgramFiles')
    if (!$LauncherPath) { $LauncherPath = Join-Path $programFiles 'denbar-instance\denbar-launcher.exe' }
    if ($LauncherPath -notmatch '^[A-Za-z]:[\\/]' -or $LauncherPath.Substring(2) -match '[:$"<>|?*\x00-\x1f]' -or
        $LauncherPath -match '(?:[. ](?:[\\/]|$))') { throw 'LauncherPath must be a literal, absolute Windows path.' }
    $full = Get-DenbarPath $LauncherPath
    if (!(Test-DenbarWithin $full $programFiles) -or [IO.Path]::GetFileName($full) -ine 'denbar-launcher.exe' -or
        (Test-Path -LiteralPath $full -PathType Container)) { throw 'LauncherPath must name denbar-launcher.exe inside Program Files.' }
    Test-DenbarWindowsAncestors $full
    return $full
}

## @brief Read the effective first scalar setting in a retained configuration.
# @param Text Sunshine configuration text.
# @param Option Literal setting name supplied by the caller.
# @return Trimmed value or an empty string when absent.
function Get-DenbarImageOption([string]$Text,[string]$Option) {
    $match = [regex]::Match($Text,('(?m)^[ \t]*'+$Option+'[ \t]*=[ \t]*([^#\r\n]*)'))
    return $match.Groups[1].Value.Trim()
}

## @brief Apply the image-owned settings while preserving unrelated machine options.
# @param Text Retained Sunshine configuration.
# @return Complete candidate configuration.
function Get-DenbarImageConfigText([string]$Text) {
    # Sunshine accepts the first occurrence of a key. Remove all occurrences
    # so older image options and flags cannot override the managed values.
    $owned = (@($script:DenbarImageSettings.Keys) + 'flags') -join '|'
    $pattern = '(?m)^[ \t]*(?:'+$owned+')[ \t]*=[ \t]*'
    if ($Text -cmatch ($pattern+'\[')) { throw 'A managed scalar option contains a list.' }
    $retained = [regex]::Replace($Text, ($pattern+'[^\r\n]*(?:\r\n|\n|\r|$)'), '')
    $lines = @(foreach ($entry in $script:DenbarImageSettings.GetEnumerator()) { $entry.Key + ' = ' + $entry.Value })
    # Of the legacy flags, only video-header replacement is unrelated to trust,
    # credential persistence or UPnP. Preserve its effective toggle parity.
    if (([regex]::Matches((Get-DenbarImageOption $Text 'flags'),'2').Count % 2) -eq 1) { $lines += 'flags = 2' }
    return ($lines -join "`r`n") + "`r`n" + $retained
}

## @brief Add the two pilot media modes to the active hardware profile.
# @param Previous Optional existing profile collection, including local qualification evidence.
# @param Configuration Retained Sunshine configuration containing any legacy adapter and output selection.
# @return Serialized profile collection for the managed candidate.
function Get-DenbarImageProfileText([string]$Previous,[string]$Configuration) {
    $id = 'denbar-cloud-pilot'
    $adapter = Get-DenbarImageOption $Configuration 'adapter_name'
    $outputId = Get-DenbarImageOption $Configuration 'output_name'
    $allowExperimental = $true
    $collection = $null
    $active = $null
    if ($Previous) {
        $collection = $Previous | ConvertFrom-Json -ErrorAction Stop
        $profiles = @($collection.profiles | Where-Object { $_.id -ceq $collection.activeProfileId })
        if ($collection.schemaVersion -ne 1 -or $profiles.Count -ne 1 -or !$profiles[0].revision) { throw 'Invalid active streaming profile.' }
        $active = $profiles[0]
        $allowExperimental = $active.allowExperimental -eq $true
    }
    $sameHardware = $active -and $active.capture -ceq 'ddx' -and $active.encoder -ceq 'nvenc' -and $active.requireHardware -eq $true
    $modes = @()
    if ($sameHardware) {
        $id = $active.id
        $adapter = [string]$active.adapterName
        $outputId = [string]$active.outputId
        $modes = @($active.allowedModes)
    } elseif ($active) {
        # Keep the original policy and its evidence together. A different
        # encoder must be qualified separately on its own display adapter.
        $adapter = ''
        $outputId = ''
        if ($collection.profiles.Count -ge 32) { throw 'No space for the NVENC profile in the existing collection.' }
        if ($collection.profiles.id -ccontains $id) { $id += '-' + [guid]::NewGuid().ToString('N') }
    }
    $missing = @(foreach ($codec in @('hevc','h264')) {
        foreach ($size in @(@(2560,1440,300),@(3840,2160,60))) {
            $existing = @($modes | Where-Object {
                $_ -and $_.codec -ceq $codec -and $_.width -eq $size[0] -and $_.height -eq $size[1] -and $_.fps -eq $size[2]
            })
            if ($existing.Count) { continue }
            [ordered]@{codec=$codec; width=$size[0]; height=$size[1]; fps=$size[2]; maxBitrateKbps=150000; qualification='Experimental'; qualificationId=''}
        }
    })
    if ($sameHardware -and !$missing.Count) { return $Previous }
    $modes += $missing
    if ($modes.Count -gt 64) { throw 'Adding the pilot modes exceeds the 64-mode profile limit.' }
    $profile = [ordered]@{
        schemaVersion=1; id=$id; revision=[guid]::NewGuid().ToString('N'); capture='ddx'; encoder='nvenc'
        adapterName=$adapter; outputId=$outputId; requireHardware=$true; allowExperimental=$allowExperimental; allowedModes=$modes
    }
    if ($sameHardware) {
        $collection.profiles = @(foreach ($item in $collection.profiles) { if ($item.id -ceq $id) { $profile } else { $item } })
    } elseif ($collection) {
        $collection.profiles = @($collection.profiles) + $profile
        $collection.activeProfileId = $id
    } else {
        $collection = [ordered]@{schemaVersion=1; activeProfileId=$id; profiles=@($profile)}
    }
    return $collection | ConvertTo-Json -Depth 12
}

## @brief Apply the cloud game entry, transport settings and hardware policy after the installer backs up the original files.
# @param ConfigRoot Candidate configuration directory created and protected by the installer.
# @param LauncherPath Optional literal path to the independent launcher.
# @param CheckOnly Compare the candidate files without writing.
# @return In check mode, true when all three managed files already match.
function Set-DenbarServiceImage([string]$ConfigRoot,[string]$LauncherPath,[switch]$CheckOnly) {
    $launcher = Resolve-DenbarImageLauncher $LauncherPath
    $root = Get-DenbarPath $ConfigRoot
    $configuration = Join-Path $root 'sunshine.conf'
    $apps = Join-Path $root 'apps.json'
    $profile = Join-Path $root 'denbar-profiles.json'
    if (Test-Path -LiteralPath ($profile+'.journal')) {
        if ($CheckOnly) { return $false }
        throw 'Finish the pending streaming profile transaction before applying the image.'
    }
    # The media process replays saved layouts during startup even with display configuration disabled.
    $displayPath = Join-Path $root 'display_device.state'
    if (Test-Path -LiteralPath $displayPath -ErrorAction Stop) {
        $displayState = Get-Item -LiteralPath $displayPath -Force -ErrorAction Stop
        if ($displayState.PSIsContainer -or $displayState.Length -gt 0) {
            if ($CheckOnly) { return $false }
            throw 'Restore the saved display layout with its previous owner before handing display control to the instance service.'
        }
    }
    $utf8 = [Text.UTF8Encoding]::new($false,$true)
    $previous = @{}
    foreach ($path in @($configuration,$apps,$profile)) {
        Get-DenbarPath $path | Out-Null
        $previous[$path] = if ([IO.File]::Exists($path)) { [IO.File]::ReadAllText($path,$utf8) } else { $null }
    }
    foreach ($key in @('file_state','credentials_file','cert','pkey','log_path')) {
        $configured = Get-DenbarImageOption $previous[$configuration] $key
        if ($configured -and [IO.Path]::GetFullPath([IO.Path]::Combine($root,$configured)) -in @($configuration,$apps,$profile)) {
            throw ('A managed image file is also used as '+$key+'. Separate the files before migration.')
        }
    }
    $game = [ordered]@{
        name=[regex]::Unescape('\u4e91\u6e38\u620f'); cmd=('"'+$launcher+'"'); elevated=$false
        'exclude-global-prep-cmd'=$true; 'auto-detach'=$false; 'wait-all'=$true; 'allow-client-quit'=$false
    }
    $desktop = [ordered]@{
        name=[regex]::Unescape('\u4e91\u684c\u9762'); elevated=$false
        'exclude-global-prep-cmd'=$true; 'auto-detach'=$false; 'wait-all'=$true; 'allow-client-quit'=$false
    }
    $desired = [ordered]@{}
    $desired[$apps] = [ordered]@{env=@{}; apps=@($game,$desktop)} | ConvertTo-Json -Depth 6
    $desired[$profile] = Get-DenbarImageProfileText $previous[$profile] $previous[$configuration]
    $desired[$configuration] = Get-DenbarImageConfigText $previous[$configuration]
    foreach ($path in $desired.Keys) {
        if ($previous[$path] -ceq $desired[$path]) { continue }
        if ($CheckOnly) { return $false }
        [IO.File]::WriteAllText($path,$desired[$path],$utf8)
    }
    if ($CheckOnly) { return $true }
}

## @brief Check the installed image before deciding whether a configuration refresh is necessary.
# @param ConfigRoot Existing managed configuration directory.
# @param LauncherPath Optional expected launcher path.
# @return True when the managed image settings match.
function Test-DenbarServiceImage([string]$ConfigRoot,[string]$LauncherPath) {
    return Set-DenbarServiceImage -ConfigRoot $ConfigRoot -LauncherPath $LauncherPath -CheckOnly
}
