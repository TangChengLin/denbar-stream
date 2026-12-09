<#
.SYNOPSIS
Run the pinned Denbar development workflow from PowerShell or VS Code.
.DESCRIPTION
All configure, native build, test and package commands enter MSYS2 UCRT64.
Run stages a full ZIP in a hash-specific directory and never installs a service.
#>
[CmdletBinding()]
param(
    [ValidateSet('Environment','Configure','Build','Test','WebTest','Docs','Package','Installer','Stage','Run')][string]$Action = 'Build',
    [ValidateSet('Release','Tests')][string]$Variant = 'Release',
    [string]$ConfigPath
)
$ErrorActionPreference = 'Stop'

# VS Code process tasks may inherit another PowerShell edition's module paths.
# Load this host's utility functions and retain the inherited paths for other tools.
$hostModules = [IO.Path]::Combine($PSHOME, 'Modules')
$env:PSModulePath = $hostModules + [IO.Path]::PathSeparator + $env:PSModulePath
Import-Module ([IO.Path]::Combine($hostModules, 'Microsoft.PowerShell.Utility', 'Microsoft.PowerShell.Utility.psd1')) -ErrorAction Stop

function Test-DenbarStage {
    <# .SYNOPSIS Verify every extracted ZIP file and the completed-stage marker before reuse. #>
    param([string]$ZipPath, [string]$StagePath, [string]$Digest, [bool]$CheckMarker = $true)
    if (-not (Test-Path -LiteralPath $StagePath)) { return $false }
    if ($CheckMarker) {
        $marker = Join-Path $StagePath '.denbar-stage.sha256'
        if (-not (Test-Path -LiteralPath $marker) -or (Get-Content -LiteralPath $marker -Raw).Trim() -cne $Digest) { return $false }
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($ZipPath)
    $prefix = [IO.Path]::GetFullPath($StagePath).TrimEnd('\') + '\'
    try {
        foreach ($entry in $archive.Entries) {
            if (-not $entry.Name) { continue }
            $file = [IO.Path]::GetFullPath((Join-Path $StagePath $entry.FullName))
            if (-not $file.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) { throw 'ZIP entry escaped its deployment directory.' }
            if (-not (Test-Path -LiteralPath $file -PathType Leaf) -or (Get-Item -LiteralPath $file).Length -ne $entry.Length) { return $false }
            $sha = [Security.Cryptography.SHA256]::Create()
            $stream = $entry.Open()
            try { $expected = ([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-','') } finally { $stream.Dispose(); $sha.Dispose() }
            if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -cne $expected) { return $false }
        }
        return $true
    } finally { $archive.Dispose() }
}

function Assert-DenbarIdle {
    <# .SYNOPSIS Reject another host or occupied default TCP/UDP ports before local startup. #>
    $servers = @(Get-CimInstance Win32_Process -Filter "Name = 'denbar-stream.exe' OR Name = 'sunshine.exe'")
    $tcp = @(Get-NetTCPConnection -State Listen -ErrorAction Stop | Where-Object { $_.LocalPort -in @(47984,47989,47990,48010) })
    $udp = @(Get-NetUDPEndpoint -ErrorAction Stop | Where-Object { $_.LocalPort -in @(47998,47999,48000) })
    if ($servers.Count -or $tcp.Count -or $udp.Count) { throw 'A host or required TCP/UDP port is already active. Keep the current instance; stop it explicitly before starting another.' }
}

# Allow read-only validation of staging helpers without running a workflow.
if ($MyInvocation.InvocationName -eq '.') { return }
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
if (-not (Test-Path -LiteralPath (Join-Path $repo 'CMakeLists.txt'))) { throw 'Run this development command from a source checkout.' }
$msysShell = 'C:\msys64\msys2_shell.cmd'
if (-not (Test-Path -LiteralPath $msysShell)) { throw 'The pinned C:\msys64 installation is missing.' }
# A running editor may still have the PATH inherited before the user updated it.
$env:Path = 'C:\msys64\ucrt64\bin;' + [Environment]::GetEnvironmentVariable('Path','Machine') + ';' + [Environment]::GetEnvironmentVariable('Path','User') + ';' + $env:Path
$gitCommand = Get-Command git.exe -ErrorAction Stop
$nodeCommand = Get-Command node.exe -ErrorAction Stop
$npmCommand = Get-Command npm.cmd -ErrorAction Stop
$env:DENBAR_NATIVE_GIT = $gitCommand.Source
$env:DENBAR_NATIVE_NODE = $nodeCommand.Source
$env:DENBAR_NATIVE_NPM = $npmCommand.Source
Push-Location $repo
$workflowLock = $null
try {
    if ($Action -ne 'Environment') {
        $lockDirectory = Join-Path $repo 'cmake-build-workflow'
        [IO.Directory]::CreateDirectory($lockDirectory) | Out-Null
        try { $workflowLock = [IO.File]::Open((Join-Path $lockDirectory 'workflow.lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None) }
        catch { throw 'Another Denbar workflow is running. Wait for it to finish before starting this task.' }
    }
    # FetchContent sub-build caches also contain absolute paths. Preserve them as
    # inactive archives when a checkout has moved; keep downloaded source trees.
    foreach ($buildName in $(if ($Action -notin @('Environment','WebTest')) { @('cmake-build-denbar','cmake-build-denbar-release') } else { @() })) {
        $deps = Join-Path $repo ($buildName + '/_deps')
        if (-not (Test-Path -LiteralPath $deps)) { continue }
        foreach ($directory in Get-ChildItem -LiteralPath $deps -Directory | Where-Object { $_.Name -match '-(subbuild|build)$' }) {
            $cache = Join-Path $directory.FullName 'CMakeCache.txt'
            if (-not (Test-Path -LiteralPath $cache)) { continue }
            $location = Select-String -LiteralPath $cache -Pattern '^CMAKE_CACHEFILE_DIR:INTERNAL=(.+)$'
            if ($location -and $location.Matches[0].Groups[1].Value -ine $directory.FullName.Replace('\','/')) {
                Rename-Item -LiteralPath $directory.FullName -NewName ($directory.Name + '.before-relocation-' + [DateTime]::UtcNow.Ticks) -ErrorAction Stop
            }
        }
    }
    if ($Action -eq 'Docs') {
        $uv = Get-Command uv.exe -ErrorAction SilentlyContinue
        $uvPath = if ($uv) { $uv.Source } else { Join-Path $repo '.superpowers/sdd/2026-10-27-denbar-stream-server-plan/downloads/uv/uv.exe' }
        if (-not (Test-Path -LiteralPath $uvPath)) { throw 'Install the uv version recorded in dependencies.lock.json before building documentation.' }
        $env:DENBAR_NATIVE_UV = $uvPath
    }

    if ($Action -eq 'Environment') {
        foreach ($name in @('gcc.exe','g++.exe','cmake.exe','cpack.exe','ninja.exe','git.exe','node.exe','npm.cmd')) {
            $command = Get-Command $name -ErrorAction Stop
            Write-Output ($name + ': ' + $command.Source)
        }
    }
    if ($Action -eq 'Run') {
        Assert-DenbarIdle
        if ($ConfigPath) { $ConfigPath = (Resolve-Path -LiteralPath $ConfigPath).Path }
    }
    $shellAction = if ($Action -in @('Stage','Run')) { 'Package' } else { $Action }
    & $msysShell -defterm -here -no-start -ucrt64 -c ('bash tools/denbar/develop.sh ' + $shellAction + ' ' + $Variant)
    if ($LASTEXITCODE -ne 0) { throw ('UCRT64 workflow failed with exit code ' + $LASTEXITCODE) }
    if ($Action -in @('Package','Stage','Run')) {
        $releaseRoot = Join-Path $repo 'cmake-build-denbar-release'
        $packageName = (Get-Content -LiteralPath (Join-Path $releaseRoot 'dist/latest-package.txt') -Raw).Trim()
        $packagePath = Join-Path $releaseRoot ('dist/' + $packageName)
        $generated = [IO.File]::ReadAllText((Join-Path $releaseRoot 'denbar-build-info.cpp'))
        $match = [regex]::Match($generated,'R"denbar\((\{[^\r\n]+\})\)denbar"')
        if (-not $match.Success) { throw 'Generated runtime build fingerprint is missing.' }
        $fingerprint = $match.Groups[1].Value | ConvertFrom-Json
        $manifest = [ordered]@{
            schemaVersion = 1; sourceCommit = $fingerprint.sourceCommit; sourceDirty = $fingerprint.sourceDirty
            dependenciesSha256 = $fingerprint.dependenciesSha256; packageName = $packageName
            packageSha256 = (Get-FileHash -LiteralPath $packagePath -Algorithm SHA256).Hash.ToLowerInvariant()
            qualification = 'Unqualified development package; runtime hardware acceptance remains separate.'
        }
        [IO.File]::WriteAllText(($packagePath + '.manifest.json'),($manifest | ConvertTo-Json),[Text.UTF8Encoding]::new($false))
    }
    if ($Action -in @('Stage','Run')) {
        $build = Join-Path $repo 'cmake-build-denbar-release'
        $latest = Get-Content -LiteralPath (Join-Path $build 'dist/latest-package.txt') -Raw
        $zip = Join-Path $build ('dist/' + $latest.Trim())
        $digest = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
        # Keep Windows PowerShell 5.1 extraction paths below MAX_PATH even with
        # the ZIP's own top-level directory and long shader file names.
        $stage = Join-Path $build ('local-deploy/' + $digest.Substring(0,16))
        if (-not (Test-DenbarStage $zip $stage $digest)) {
            if (Test-Path -LiteralPath $stage) { Rename-Item -LiteralPath $stage -NewName ([IO.Path]::GetFileName($stage) + '.incomplete-' + [DateTime]::UtcNow.Ticks) }
            $temporary = Join-Path (Split-Path $stage) ('tmp-' + [guid]::NewGuid().ToString('N').Substring(0,12))
            if (Test-Path -LiteralPath $temporary) { throw 'Temporary deployment directory already exists; preserve it for inspection.' }
            Expand-Archive -LiteralPath $zip -DestinationPath $temporary -ErrorAction Stop
            if (-not (Test-DenbarStage $zip $temporary $digest $false)) { throw 'Extracted package failed file verification.' }
            [IO.File]::WriteAllText((Join-Path $temporary '.denbar-stage.sha256'),$digest,[Text.Encoding]::ASCII)
            Rename-Item -LiteralPath $temporary -NewName ([IO.Path]::GetFileName($stage)) -ErrorAction Stop
        }
        Write-Output ('Verified local deployment: ' + $stage)
        if ($Action -eq 'Stage') { return }
        $executables = @(Get-ChildItem -LiteralPath $stage -Filter denbar-stream.exe -Recurse -File)
        if ($executables.Count -ne 1) { throw 'The staged package must contain exactly one denbar-stream.exe.' }
        if (-not $ConfigPath) {
            $data = Join-Path $build 'local-runtime'
            [IO.Directory]::CreateDirectory((Join-Path $data 'credentials')) | Out-Null
            $ConfigPath = Join-Path $data 'sunshine.conf'
            if (-not (Test-Path -LiteralPath $ConfigPath)) {
                $entries = @{
                    file_apps = (Join-Path $data 'apps.json'); file_state = (Join-Path $data 'sunshine_state.json')
                    credentials_file = (Join-Path $data 'sunshine_state.json'); log_path = (Join-Path $data 'sunshine.log')
                    pkey = (Join-Path $data 'credentials/cakey.pem'); cert = (Join-Path $data 'credentials/cacert.pem')
                }
                $text = ($entries.GetEnumerator() | ForEach-Object { $_.Key + ' = ' + $_.Value.Replace('\','/') }) -join "`n"
                [IO.File]::WriteAllText($ConfigPath,$text,[Text.UTF8Encoding]::new($false))
            }
        }
        $ConfigPath = (Resolve-Path -LiteralPath $ConfigPath).Path
        # Keep a hidden console so Sunshine can use its standalone restart path.
        Assert-DenbarIdle
        $process = Start-Process -FilePath $executables[0].FullName -ArgumentList ('"{0}"' -f $ConfigPath) -WorkingDirectory $executables[0].DirectoryName -WindowStyle Hidden -PassThru
        Write-Output ('Isolated Sunshine PID ' + $process.Id + '; https://localhost:47990; config: ' + $ConfigPath)
    }
} finally { if ($workflowLock) { $workflowLock.Dispose() }; Pop-Location }
