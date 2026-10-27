<#
.SYNOPSIS
Create a credential-free report from authenticated diagnostics and explicit measured evidence.
.DESCRIPTION
Writes only the requested report. Never changes the host profile or promotes a mode to Verified.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$DiagnosticsPath,
    [Parameter(Mandatory = $true)][string]$HardwareInventoryPath,
    [Parameter(Mandatory = $true)][string]$OutputPath,
    [ValidateSet('standard-moonlight', 'rk3576-moonlight-embedded', 'denbar-shell')][string]$ClientKind = 'standard-moonlight',
    [string]$ClientVersion,
    [string]$ClientReportPath,
    [string]$ClientDependenciesPath,
    [string]$FrameSamplesPath,
    [string]$RunId
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'session-statistics.ps1')
$evidenceHashes = @{}

function Read-DenbarEvidence {
    <# .SYNOPSIS Read bounded JSON evidence without evaluating any content. #>
    param([string]$Path, [long]$MaximumBytes = 1048576)
    $file = Get-Item -LiteralPath $Path -ErrorAction Stop
    if ($file.PSIsContainer -or $file.Length -gt $MaximumBytes) { throw 'Evidence is not a bounded regular JSON file.' }
    $bytes = [IO.File]::ReadAllBytes($file.FullName)
    if ($bytes.Length -gt $MaximumBytes) { throw 'Evidence changed beyond its size bound.' }
    $sha = [Security.Cryptography.SHA256]::Create()
    try { $script:evidenceHashes[$file.FullName] = ([BitConverter]::ToString($sha.ComputeHash($bytes))).Replace('-', '').ToLowerInvariant() } finally { $sha.Dispose() }
    return [Text.UTF8Encoding]::new($false, $true).GetString($bytes).TrimStart([char]0xfeff) | ConvertFrom-Json
}
function Get-DenbarEvidenceHash {
    <# .SYNOPSIS Hash an explicit evidence file; absent evidence stays unknown. #>
    param([string]$Path)
    if (-not $Path) { return $null }
    $full = [IO.Path]::GetFullPath($Path)
    if ($script:evidenceHashes.ContainsKey($full)) { return $script:evidenceHashes[$full] }
    $sha = [Security.Cryptography.SHA256]::Create()
    $stream = [IO.File]::OpenRead($full)
    try { return ([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-', '').ToLowerInvariant() } finally { $stream.Dispose(); $sha.Dispose() }
}

function Assert-DenbarObject {
    <# .SYNOPSIS Reject arrays/scalars where a JSON object is required. #>
    param($Value, [string[]]$Required = @())
    if ($Value -isnot [pscustomobject]) { throw 'Expected a JSON object.' }
    foreach ($name in $Required) { if ($null -eq $Value.PSObject.Properties[$name]) { throw "Missing evidence field: $name" } }
}
function Get-DenbarScalar {
    <# .SYNOPSIS Validate exact scalar types without string or Boolean coercion. #>
    param($Value, [string]$Kind)
    if ($null -eq $Value) { return $null }
    $valid = switch ($Kind) {
        'string' { $Value -is [string] -and $Value.Length -le 512 }
        'bool' { $Value -is [bool] }
        'integer' { ($Value -is [int] -or $Value -is [long]) -and $Value -ge 0 }
        'number' { ($Value -is [int] -or $Value -is [long] -or $Value -is [double] -or $Value -is [decimal]) -and $Value -ge 0 -and -not [double]::IsInfinity($Value) -and -not [double]::IsNaN($Value) }
        default { $false }
    }
    if (-not $valid) { throw "Invalid evidence scalar ($Kind)." }
    return $Value
}
function Select-DenbarFields {
    <# .SYNOPSIS Project nested objects through a typed allowlist; omit unknown fields entirely. #>
    param($Value, [hashtable]$Fields)
    if ($null -eq $Value) { return $null }
    Assert-DenbarObject $Value
    $result = [ordered]@{}
    foreach ($field in $Fields.Keys) { $result[$field] = Get-DenbarScalar $Value.$field $Fields[$field] }
    return $result
}
function Select-DenbarArray {
    <# .SYNOPSIS Project a bounded array of typed hardware objects. #>
    param($Value, [hashtable]$Fields)
    if ($null -eq $Value) { return $null }
    if ($Value -isnot [array] -or $Value.Count -gt 64) { throw 'Expected a bounded hardware array.' }
    $result = @($Value | ForEach-Object { Assert-DenbarObject $_; Select-DenbarFields $_ $Fields })
    return ,$result
}
function Assert-DenbarEnvelope {
    <# .SYNOPSIS Require a literal schema version and a 128-bit hexadecimal run ID. #>
    param($Value)
    Assert-DenbarObject $Value @('schemaVersion', 'runId')
    if (($Value.schemaVersion -isnot [int] -and $Value.schemaVersion -isnot [long]) -or $Value.schemaVersion -ne 1 -or
        $Value.runId -isnot [string] -or $Value.runId -cnotmatch '^[0-9a-fA-F]{32}$') { throw 'Expected schema-1 evidence with a real hexadecimal runId.' }
}

$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$diagnostics = Read-DenbarEvidence $DiagnosticsPath
Assert-DenbarEnvelope $diagnostics
Assert-DenbarObject $diagnostics @('selection', 'requestedMedia', 'encoderConfiguration', 'profileRevision', 'stage', 'error')
Assert-DenbarObject $diagnostics.selection
if ($RunId -and $RunId -cne $diagnostics.runId) { throw 'Requested runId does not match the server diagnostics.' }
$RunId = $diagnostics.runId
$hardware = Read-DenbarEvidence $HardwareInventoryPath
Assert-DenbarObject $hardware
$commit = $null
$dirty = $null
if ((Test-Path -LiteralPath (Join-Path $repository '.git')) -and (Get-Command git -ErrorAction SilentlyContinue)) {
    $candidate = & git -C $repository rev-parse HEAD 2>$null
    if ($LASTEXITCODE -eq 0 -and $candidate -is [string] -and $candidate -cmatch '^[0-9a-f]{40}$') {
        $commit = $candidate
        $changes = @(& git -C $repository status --porcelain --untracked-files=normal --ignore-submodules=all 2>$null)
        if ($LASTEXITCODE -eq 0) { $dirty = $changes.Count -gt 0 }
    }
}
$build = Select-DenbarFields $diagnostics.build @{ sourceCommit = 'string'; sourceDirty = 'bool'; dependenciesSha256 = 'string' }
$stageTiming = Select-DenbarFields $diagnostics.stageTiming @{ clockDomain = 'string'; reservedUs = 'integer'; negotiatedUs = 'integer'; encoderCreatedUs = 'integer'; errorUs = 'integer' }
if ($null -ne $stageTiming) {
    if ($stageTiming.clockDomain -cne 'server-steady' -or $null -eq $stageTiming.reservedUs -or $stageTiming.reservedUs -ne 0) { throw 'Stage timings require the server steady clock and reservation origin zero.' }
    if ($null -ne $stageTiming.negotiatedUs -and $null -ne $stageTiming.encoderCreatedUs -and $stageTiming.encoderCreatedUs -lt $stageTiming.negotiatedUs) { throw 'Encoder creation cannot precede the negotiated request.' }
}
if ($null -ne $build.sourceCommit -and $build.sourceCommit -cnotmatch '^[0-9a-f]{40}$') { throw 'Invalid runtime source fingerprint.' }
if ($null -ne $build.dependenciesSha256 -and $build.dependenciesSha256 -cnotmatch '^[0-9a-f]{64}$') { throw 'Invalid runtime dependency fingerprint.' }
$client = $null
if ($ClientReportPath) {
    $client = Read-DenbarEvidence $ClientReportPath
    Assert-DenbarEnvelope $client
    if ($client.runId -cne $RunId) { throw 'Client report must use the same schema and runId.' }
    Get-DenbarScalar $client.sourceCommit 'string' | Out-Null
    if ($null -ne $client.sourceCommit -and $client.sourceCommit -cnotmatch '^[0-9a-f]{40}$') { throw 'Client sourceCommit must be null or a full source fingerprint.' }
}
$layers = [ordered]@{}
foreach ($layer in @('captured', 'encoded', 'received', 'decoded', 'submitted', 'presented', 'physical')) {
    $layers[$layer] = @{ status = 'unknown'; reason = 'No measured frame-ID observations supplied.'; windows = @() }
}
if ($FrameSamplesPath) {
    $observations = Read-DenbarEvidence $FrameSamplesPath 67108864
    Assert-DenbarEnvelope $observations
    if ($observations.runId -cne $RunId -or $observations.windows -isnot [array]) { throw 'Frame samples belong to a different run or have no windows array.' }
    foreach ($window in @($observations.windows)) {
        Assert-DenbarObject $window @('layer', 'frameIdSource', 'clockDomain', 'startNs', 'endNs', 'sequentialFrameIds', 'samples')
        foreach ($field in @('layer', 'frameIdSource', 'clockDomain')) { Get-DenbarScalar $window.$field 'string' | Out-Null }
        foreach ($field in @('startNs', 'endNs')) { if ($null -eq $window.$field) { throw 'Missing window bound.' }; Get-DenbarScalar $window.$field 'integer' | Out-Null }
        if ($window.sequentialFrameIds -isnot [bool] -or $window.samples -isnot [array]) { throw 'Expected Boolean sequentialFrameIds and an array of samples.' }
        if (-not $window.layer -or -not $layers.Contains($window.layer) -or [string]::IsNullOrWhiteSpace($window.frameIdSource)) { throw 'Each measured window requires a known layer and an explicit dynamic frame-ID source.' }
        $statistics = Measure-DenbarFrameWindow -Samples $window.samples -StartNs $window.startNs -EndNs $window.endNs -ClockDomain $window.clockDomain -SequentialFrameIds:$window.sequentialFrameIds
        $statistics['frameIdSource'] = $window.frameIdSource
        $layers[$window.layer].status = 'observed'
        $layers[$window.layer].reason = $null
        $layers[$window.layer].windows += @($statistics)
    }
}
$selection = $diagnostics.selection
$presenter = $client.presenter
$mediaFields = @{ codec = 'string'; width = 'integer'; height = 'integer'; targetFps = 'integer'; bitrateKbps = 'integer' }
$report = [ordered]@{
    schemaVersion = 1
    runId = $RunId
    observedAtUtc = [DateTime]::UtcNow.ToString('o')
    collector = @{ sourceCommit = $commit; sourceDirty = $dirty; dependenciesSha256 = Get-DenbarEvidenceHash (Join-Path $repository 'docs\denbar\dependencies.lock.json') }
    server = @{
        sourceCommit = $build.sourceCommit; sourceDirty = $build.sourceDirty; dependenciesSha256 = $build.dependenciesSha256; binarySha256 = $null
        profileRevision = Get-DenbarScalar $diagnostics.profileRevision 'string'
        hardwareInventorySha256 = Get-DenbarEvidenceHash $HardwareInventoryPath
        hardware = @{
            os = Select-DenbarFields $hardware.os @{ caption = 'string'; version = 'string'; build = 'string'; architecture = 'string' }
            cpu = Select-DenbarFields $hardware.cpu @{ name = 'string'; cores = 'integer'; logicalProcessors = 'integer' }
            ramBytes = Get-DenbarScalar $hardware.ramBytes 'integer'
            gpus = Select-DenbarArray $hardware.gpus @{ name = 'string'; driverVersion = 'string'; driverDate = 'string'; status = 'string'; actualEncoder = 'string'; adapterId = 'string'; vendorId = 'string'; deviceId = 'string' }
            displays = Select-DenbarArray $hardware.displays @{ name = 'string'; outputId = 'string'; width = 'integer'; height = 'integer'; refreshHz = 'number'; source = 'string'; monitor = 'string'; targetId = 'integer'; refreshNumerator = 'integer'; refreshDenominator = 'integer'; active = 'bool'; evidence = 'string' }
        }
    }
    client = @{
        kind = $ClientKind; version = Get-DenbarScalar $ClientVersion 'string'; sourceCommit = Get-DenbarScalar $client.sourceCommit 'string'
        dependenciesSha256 = Get-DenbarEvidenceHash $ClientDependenciesPath
        presenter = Select-DenbarFields $presenter @{ backend = 'string'; qpa = 'string'; owner = 'string'; fourcc = 'string'; modifier = 'string' }
        reportSha256 = Get-DenbarEvidenceHash $ClientReportPath
    }
    selection = Select-DenbarFields $selection @{ requestedEncoder = 'string'; actualEncoder = 'string'; captureBackend = 'string'; captureAdapter = 'string'; encodeAdapter = 'string'; outputId = 'string'; captureAdapterId = 'string'; encodeAdapterId = 'string'; hardware = 'bool'; error = 'string' }
    media = @{ requested = Select-DenbarFields $diagnostics.requestedMedia $mediaFields; encoderConfiguration = Select-DenbarFields $diagnostics.encoderConfiguration $mediaFields; codecImplementation = Get-DenbarScalar $diagnostics.codecImplementation 'string'; parsedBitstream = $null }
    measurements = @{ layers = $layers; stageLatency = $stageTiming; inputToPhoton = $null; clockCalibration = $null }
    evidence = @{ diagnosticsSha256 = Get-DenbarEvidenceHash $DiagnosticsPath; frameSamplesSha256 = Get-DenbarEvidenceHash $FrameSamplesPath }
    qualification = @{ status = 'Pending'; reason = 'This collector does not infer physical throughput or hardware qualification.'; g3ThirtyMinutes = $null; thermalTwoHours = $null; menuTransitions100 = $null; reconnects20 = $null }
    pipeline = @{ stage = Get-DenbarScalar $diagnostics.stage 'string'; error = Get-DenbarScalar $diagnostics.error 'string' }
}
$output = [IO.Path]::GetFullPath($OutputPath)
if (Test-Path -LiteralPath $output) { throw 'Refusing to overwrite an existing report; choose a new output path.' }
$json = $report | ConvertTo-Json -Depth 24
$stream = [IO.File]::Open($output, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
try {
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes($json)
    $stream.Write($bytes, 0, $bytes.Length)
    $stream.Flush()
} finally { $stream.Dispose() }
Write-Output $output
