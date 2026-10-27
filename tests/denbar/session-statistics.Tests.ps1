<# .SYNOPSIS Real statistics regressions for shared run reports. #>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\tools\denbar\session-statistics.ps1')
$checks = 0
function Assert-Statistic {
    <# .SYNOPSIS Fail immediately on a fabricated or incorrect measurement statistic. #>
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw $Message }
    $script:checks++
}
$samples = @(
    @{ frameId = 0; timestampNs = 0; clockDomain = 'capture-qpc'; latencyNs = 1000000 },
    @{ frameId = 0; timestampNs = 10000000; clockDomain = 'capture-qpc'; latencyNs = 2000000 },
    @{ frameId = 2; timestampNs = 20000000; clockDomain = 'capture-qpc'; latencyNs = 3000000 },
    @{ frameId = 3; timestampNs = 30000000; clockDomain = 'capture-qpc'; latencyNs = 4000000 }
)
$result = Measure-DenbarFrameWindow $samples 0 30000000 'capture-qpc' -SequentialFrameIds
Assert-Statistic ($result.distinctFrames -eq 2) 'Duplicate IDs and the exclusive window boundary must not count as new frames.'
Assert-Statistic ($result.duplicates -eq 1) 'Repeated ID must be counted separately.'
Assert-Statistic ($result.drops -eq 1) 'Sequential gap is bounded by the observed span.'
Assert-Statistic ([Math]::Abs($result.distinctFps - (2 / 0.03)) -lt 0.00001) 'Rate denominator must be the complete declared window.'
Assert-Statistic ($result.latencyMs.sampleCount -eq 3 -and $result.latencyMs.p95 -eq 3 -and $result.latencyMs.p99 -eq 3) 'Quantiles must come from actual samples using nearest rank.'
Assert-Statistic ($result.frameIntervalMs.sampleCount -eq 1 -and $result.frameIntervalMs.p99 -eq 20) 'Duplicate timestamps must not shorten the distinct-frame interval.'
$samples = @(
    @{ frameId = 2; timestampNs = 10000000; clockDomain = 'capture-qpc' },
    @{ frameId = 1; timestampNs = 20000000; clockDomain = 'capture-qpc'; latencyNs = -1 },
    @{ frameId = 3; timestampNs = 15000000; clockDomain = 'capture-qpc' },
    @{ frameId = 4; timestampNs = 25000000; clockDomain = 'client-clock' }
)
$result = Measure-DenbarFrameWindow $samples 0 30000000 'capture-qpc'
Assert-Statistic ($result.distinctFrames -eq 2 -and $result.outOfOrder -eq 1) 'Out-of-order frame IDs remain explicit observations.'
Assert-Statistic ($result.invalidSamples -eq 2) 'Clock rollback and clock-domain mismatch must be excluded.'
Assert-Statistic ($null -eq $result.drops) 'Arbitrary frame IDs cannot imply source drops.'
Assert-Statistic ($null -eq $result.latencyMs) 'Negative latency cannot become a sample or inferred percentile.'
Assert-Statistic ($result.frameIntervalMs.p99 -ge 0) 'No clock behavior may generate negative intervals.'
$empty = Measure-DenbarFrameWindow @() 0 100 'capture-qpc'
Assert-Statistic ($null -eq $empty.latencyMs -and $null -eq $empty.frameIntervalMs) 'No samples means unknown quantiles.'
$failed = $false
try { Measure-DenbarFrameWindow @() 100 100 'capture-qpc' | Out-Null } catch { $failed = $true }
Assert-Statistic $failed 'An empty or reversed time window must be rejected.'
$arrayClock = Measure-DenbarFrameWindow @(@{ frameId = 1; timestampNs = 1; clockDomain = @('qpc', 'qpc') }) 0 100 'qpc'
Assert-Statistic ($arrayClock.invalidSamples -eq 1 -and $arrayClock.distinctFrames -eq 0) 'A clock-domain array is invalid, never matching text.'
$wrapped = Measure-DenbarFrameWindow @(@{ frameId = 4294967295L; timestampNs = 1; clockDomain = 'qpc' }, @{ frameId = 0; timestampNs = 2; clockDomain = 'qpc' }) 0 100 'qpc' -SequentialFrameIds
Assert-Statistic ($null -eq $wrapped.drops -and $wrapped.distinctFrames -eq 2) 'A counter wrap/reset requires an epoch; do not invent billions of dropped frames.'
Write-Output "Session-statistics regression checks passed: $checks"
