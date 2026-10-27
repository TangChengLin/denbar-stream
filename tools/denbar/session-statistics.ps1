<# .SYNOPSIS Frame-window statistics from measured IDs in one declared clock domain. #>
function Measure-DenbarFrameWindow {
    <#
    .SYNOPSIS Count distinct frames in [StartNs, EndNs) without inventing physical presentation data.
    .PARAMETER Samples
    Ordered observations with frameId, timestampNs, clockDomain and optional latencyNs.
    .PARAMETER StartNs
    Inclusive window start in the supplied clock domain.
    .PARAMETER EndNs
    Exclusive window end in the same clock domain.
    .PARAMETER ClockDomain
    Exact local measurement clock identity, never a cross-machine subtraction assumption.
    .PARAMETER SequentialFrameIds
    Permit gap counting inside the observed frame-ID span only for a sequential source.
    #>
    param([object[]]$Samples, [long]$StartNs, [long]$EndNs, [string]$ClockDomain, [switch]$SequentialFrameIds)
    if ($StartNs -lt 0 -or $EndNs -le $StartNs -or [string]::IsNullOrWhiteSpace($ClockDomain)) {
        throw 'A positive half-open window and explicit clock domain are required.'
    }
    $seen = [System.Collections.Generic.HashSet[long]]::new()
    $latencies = [System.Collections.Generic.List[long]]::new()
    $intervals = [System.Collections.Generic.List[long]]::new()
    $lastTimestamp = $null
    $lastDistinctTimestamp = $null
    $highestId = $null
    $lowestId = $null
    $duplicates = 0
    $invalid = 0
    $invalidLatency = 0
    $outOfOrder = 0
    foreach ($sample in $Samples) {
        $timestamp = $sample.timestampNs
        $frame = $sample.frameId
        if (($timestamp -isnot [int] -and $timestamp -isnot [long]) -or $timestamp -lt 0 -or
            ($frame -isnot [int] -and $frame -isnot [long]) -or $frame -lt 0 -or $frame -gt 4294967295 -or
            $sample.clockDomain -isnot [string] -or
            $sample.clockDomain -cne $ClockDomain) {
            $invalid++
            continue
        }
        if ($null -ne $lastTimestamp -and $timestamp -lt $lastTimestamp) {
            $invalid++
            continue
        }
        $lastTimestamp = $timestamp
        if ($timestamp -lt $StartNs -or $timestamp -ge $EndNs) { continue }
        if ($null -ne $sample.latencyNs) {
            $latency = $sample.latencyNs
            if (($latency -is [int] -or $latency -is [long]) -and $latency -ge 0) { $latencies.Add($latency) }
            else { $invalidLatency++ }
        }
        if (-not $seen.Add($frame)) {
            $duplicates++
            continue
        }
        if ($null -ne $highestId -and $frame -lt $highestId) { $outOfOrder++ }
        if ($null -eq $highestId -or $frame -gt $highestId) { $highestId = $frame }
        if ($null -eq $lowestId -or $frame -lt $lowestId) { $lowestId = $frame }
        if ($null -ne $lastDistinctTimestamp) { $intervals.Add($timestamp - $lastDistinctTimestamp) }
        $lastDistinctTimestamp = $timestamp
    }
    $drops = $null
    if ($SequentialFrameIds -and $seen.Count -gt 0 -and $outOfOrder -eq 0) { $drops = $highestId - $lowestId + 1 - $seen.Count }
    return [ordered]@{
        clockDomain = $ClockDomain; startNs = $StartNs; endNs = $EndNs; boundary = '[start,end)'
        distinctFrames = $seen.Count; duplicates = $duplicates; drops = $drops
        dropDefinition = 'Missing sequential IDs inside an observed monotonic span only; unknown unless enabled and without reordering, wrap or reset.'
        invalidSamples = $invalid; invalidLatencySamples = $invalidLatency; outOfOrder = $outOfOrder
        distinctFps = $seen.Count * 1000000000.0 / ($EndNs - $StartNs)
        latencyMs = Get-DenbarDistribution $latencies.ToArray() 'All valid in-window latencyNs observations, including duplicate-frame observations.'
        frameIntervalMs = Get-DenbarDistribution $intervals.ToArray() 'Intervals between successive distinct in-window frame observations in input arrival order.'
    }
}

function Get-DenbarDistribution {
    <#
    .SYNOPSIS Exact nearest-rank quantiles from supplied nanosecond samples; no sample means unknown.
    .PARAMETER Values
    Observed nonnegative durations, never averages or inferred values.
    .PARAMETER Definition
    Human-readable sample population definition included with the result.
    #>
    param([long[]]$Values, [string]$Definition)
    if ($Values.Count -eq 0) { return $null }
    $sorted = @($Values | Sort-Object)
    $quantiles = @{}
    foreach ($percentile in @(50, 95, 99)) {
        $index = [int][Math]::Ceiling($sorted.Count * $percentile / 100.0) - 1
        $quantiles["p$percentile"] = $sorted[$index] / 1000000.0
    }
    return [ordered]@{
        unit = 'ms'; sampleCount = $sorted.Count; sampleDefinition = $Definition; method = 'nearest-rank'
        min = $sorted[0] / 1000000.0; max = $sorted[-1] / 1000000.0
        p50 = $quantiles.p50; p95 = $quantiles.p95; p99 = $quantiles.p99
    }
}
