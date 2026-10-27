<# .SYNOPSIS Exercise the real report CLI against hostile nested metadata and mismatched runs. #>
$ErrorActionPreference = 'Stop'
$env:PSModulePath = Join-Path $PSHOME 'Modules'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$root = Join-Path $repo ('.superpowers\report-tests-' + [guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($root) | Out-Null
$checks = 0
function Assert-Report {
    <# .SYNOPSIS Stop when report content invents or exposes evidence. #>
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw $Message }
    $script:checks++
}
function Write-Fixture {
    <# .SYNOPSIS Save explicit UTF-8 JSON input. #>
    param([string]$Name, $Value)
    $Value | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath (Join-Path $root $Name) -Encoding UTF8
}
function Invoke-Collector {
    <# .SYNOPSIS Run production CLI in a separate process and retain its real exit code. #>
    param([string]$Name, [string[]]$Extra = @(), [string]$Collector = (Join-Path $repo 'tools\denbar\collect-session-report.ps1'))
    $ErrorActionPreference = 'Continue'
    & powershell.exe -NoProfile -File $Collector -DiagnosticsPath (Join-Path $root 'diag.json') -HardwareInventoryPath (Join-Path $root 'hardware.json') -OutputPath (Join-Path $root $Name) @Extra *> (Join-Path $root 'latest.log')
    $result = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    return $result
}
try {
    $run = '0123456789abcdef0123456789abcdef'
    $diag = @{ schemaVersion = 1; runId = $run; profileRevision = 'test'; selection = @{ requestedEncoder = 'quicksync'; actualEncoder = 'quicksync'; hardware = $true }; requestedMedia = @{ codec = 'hevc'; width = 1920; height = 1080; targetFps = 60; bitrateKbps = 20000; password = 'SECRET-SENTINEL' }; encoderConfiguration = $null; stage = 'encoder_created'; error = '' }
    Write-Fixture 'diag.json' $diag
    Write-Fixture 'hardware.json' @{ os = @{ caption = 'Windows'; privateKey = 'SECRET-SENTINEL' }; cpu = @{ name = 'test'; credentials = 'SECRET-SENTINEL' }; gpus = @(@{ name = 'UHD'; password = 'SECRET-SENTINEL' }); displays = @(@{ name = 'display'; privateKey = 'SECRET-SENTINEL' }) }
    Assert-Report ((Invoke-Collector 'safe.json') -eq 0) 'Valid sparse evidence must produce a report.'
    $text = Get-Content -LiteralPath (Join-Path $root 'safe.json') -Raw
    Assert-Report (-not $text.Contains('SECRET-SENTINEL')) 'Unknown nested fields leaked into the shared report.'
    $report = $text | ConvertFrom-Json
    Assert-Report ($report.runId -ceq $run -and $report.qualification.status -ceq 'Pending') 'Collector must preserve run identity without promoting qualification.'
    Assert-Report ($null -eq $report.server.sourceCommit -and $report.collector.sourceCommit -match '^[0-9a-f]{40}$') 'Collector checkout is not proof of running server build identity.'
    Assert-Report ($report.measurements.layers.physical.status -ceq 'unknown') 'Absent physical evidence must remain unknown.'
    $diag.stageTiming = @{ clockDomain = 'server-steady'; reservedUs = 0; negotiatedUs = 150; encoderCreatedUs = 4200; errorUs = $null; password = 'SECRET-SENTINEL' }
    Write-Fixture 'diag.json' $diag
    Assert-Report ((Invoke-Collector 'timed.json') -eq 0) 'Valid server stage timings must be collected.'
    $timedText = Get-Content -LiteralPath (Join-Path $root 'timed.json') -Raw
    $timed = $timedText | ConvertFrom-Json
    Assert-Report ($timed.measurements.stageLatency.encoderCreatedUs -eq 4200 -and -not $timedText.Contains('SECRET-SENTINEL')) 'Stage timings must retain observed offsets through a typed allowlist.'
    $diag.stageTiming.clockDomain = 'client-clock'
    Write-Fixture 'diag.json' $diag
    Assert-Report ((Invoke-Collector 'bad-clock.json') -ne 0) 'Uncalibrated stage clock domains must be rejected.'
    $diag.stageTiming.clockDomain = 'server-steady'
    $diag.stageTiming.encoderCreatedUs = 149
    Write-Fixture 'diag.json' $diag
    Assert-Report ((Invoke-Collector 'backwards-stage.json') -ne 0) 'A successful encoder cannot predate its complete request.'
    $diag.Remove('stageTiming')
    Write-Fixture 'diag.json' $diag
    Write-Fixture 'client.json' @{ schemaVersion = 1; runId = $run; sourceCommit = 'main' }
    Assert-Report ((Invoke-Collector 'bad-commit.json' @('-ClientReportPath', (Join-Path $root 'client.json'))) -ne 0) 'Source branches must not masquerade as commit fingerprints.'
    $diag.build = @{ sourceCommit = 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa'; sourceDirty = $true; dependenciesSha256 = ('b' * 64) }
    Write-Fixture 'diag.json' $diag
    $package = Join-Path $root 'package'
    [IO.Directory]::CreateDirectory((Join-Path $package 'tools\denbar')) | Out-Null
    [IO.Directory]::CreateDirectory((Join-Path $package 'docs\denbar')) | Out-Null
    Copy-Item -LiteralPath (Join-Path $repo 'tools\denbar\collect-session-report.ps1'), (Join-Path $repo 'tools\denbar\session-statistics.ps1') -Destination (Join-Path $package 'tools\denbar')
    Copy-Item -LiteralPath (Join-Path $repo 'docs\denbar\dependencies.lock.json') -Destination (Join-Path $package 'docs\denbar')
    Assert-Report ((Invoke-Collector 'packaged.json' @() (Join-Path $package 'tools\denbar\collect-session-report.ps1')) -eq 0) 'An installed package without .git must collect reports.'
    $packaged = Get-Content -LiteralPath (Join-Path $root 'packaged.json') -Raw | ConvertFrom-Json
    Assert-Report ($null -eq $packaged.collector.sourceCommit -and $packaged.server.sourceCommit -ceq $diag.build.sourceCommit) 'Runtime provenance must survive a collector without a checkout.'
    foreach ($field in @('sourceCommit', 'dependenciesSha256')) {
        $saved = $diag.build[$field]
        $diag.build[$field] = ''
        Write-Fixture 'diag.json' $diag
        Assert-Report ((Invoke-Collector ('empty-' + $field + '.json')) -ne 0) 'Empty runtime fingerprints must be null or valid hashes.'
        $diag.build[$field] = $saved
    }
    Write-Fixture 'diag.json' $diag
    foreach ($field in @('gpus', 'displays')) {
        Write-Fixture 'hardware.json' @{ $field = @($null) }
        Assert-Report ((Invoke-Collector ('null-' + $field + '.json')) -ne 0) 'Hardware arrays must contain objects, never null members.'
    }
    Write-Fixture 'hardware.json' @{}
    $diag.Remove('build')
    Write-Fixture 'diag.json' $diag
    Assert-Report ((Invoke-Collector 'safe.json') -ne 0) 'Existing reports must never be overwritten.'
    Assert-Report ((Invoke-Collector 'mismatch.json' @('-RunId', 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa')) -ne 0) 'Mismatched runId must fail.'
    Write-Fixture 'frames.json' @{ schemaVersion = 1; runId = $run; windows = @(@{ layer = 'presented'; frameIdSource = 'dynamic-counter'; clockDomain = 'test-clock'; startNs = 0; endNs = 1000000000; sequentialFrameIds = 'false'; samples = @() }) }
    Assert-Report ((Invoke-Collector 'coerced.json' @('-FrameSamplesPath', (Join-Path $root 'frames.json'))) -ne 0) 'String false must not be coerced into sequential=true.'
    $diag.selection.hardware = @{ password = 'SECRET-SENTINEL' }
    Write-Fixture 'diag.json' $diag
    Assert-Report ((Invoke-Collector 'wrong-type.json') -ne 0) 'A nested object in a scalar field must fail.'
    Assert-Report (-not (Test-Path -LiteralPath (Join-Path $root 'wrong-type.json'))) 'Invalid evidence must not create an output.'
    $diag.selection.hardware = $true
    $diag.runId = @('a', 'b')
    Write-Fixture 'diag.json' $diag
    Assert-Report ((Invoke-Collector 'array-run.json') -ne 0) 'An array runId must fail without string coercion.'
    $diag.runId = $run
    $diag.schemaVersion = '1'
    Write-Fixture 'diag.json' $diag
    Assert-Report ((Invoke-Collector 'string-schema.json') -ne 0) 'String schemaVersion must fail.'
    $diag.schemaVersion = 1
    $diag.Remove('selection')
    Write-Fixture 'diag.json' $diag
    Assert-Report ((Invoke-Collector 'missing.json') -ne 0) 'Missing diagnostics fields must fail.'
    Copy-Item -LiteralPath (Join-Path $root 'safe.json') -Destination (Join-Path $repo '.superpowers\sdd\2026-10-27-denbar-stream-server-plan\collector-test-report.json')
    Write-Output "Collector regression checks passed: $checks"
} finally {
    $expected = [IO.Path]::GetFullPath((Join-Path $repo '.superpowers')) + [IO.Path]::DirectorySeparatorChar
    if (-not [IO.Path]::GetFullPath($root).StartsWith($expected, [StringComparison]::OrdinalIgnoreCase)) { throw 'Unsafe fixture cleanup target.' }
    Remove-Item -LiteralPath $root -Recurse -Force
}
