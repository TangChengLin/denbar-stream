<# .SYNOPSIS Verify read-only ACL diagnostics for an interrupted upgrade without accessing installed services. #>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../tools/denbar/diagnose-recovery-acl.ps1')

function Assert([bool]$Condition,[string]$Message) { if (!$Condition) { throw $Message } }

$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
$fixture = Join-Path $tempRoot ('denbar-acl-diag-' + [guid]::NewGuid().ToString('N'))
$data = Join-Path $fixture 'data'
$base = Join-Path $fixture 'versions'
$id = '1234567890abcdef1234567890abcdef'
$backup = Join-Path $data ('backups\' + $id)
$ledger = Join-Path $data 'deployment.json'
$journal = Join-Path $data 'transaction.json'
$script:inspected = @{}
$script:refusal = ''

function Test-DenbarWindowsProtection([string]$Path,[bool]$Private,[bool]$Recurse=$true) {
    $script:inspected[$Path] = @{ private = $Private; recursive = $Recurse }
    if ($Path -eq $script:refusal) { throw "ACL refusal at $Path for test SID" }
}

function New-TestRecord([int]$Version,[string]$Root) {
    @{
        schemaVersion = $Version
        installRoot = $Root
        wrapper = Join-Path $Root 'tools\sunshinesvc.exe'
        configRoot = Join-Path $Root 'config'
    }
}

try {
    $prior = New-TestRecord 1 (Join-Path $base '923b70d7-a5248f42ca77-2250cd1a')
    $next = New-TestRecord 2 (Join-Path $base '84b050ec-7570820e072c-12345678')
    $txn = @{schemaVersion=1;id=$id;phase='rollingBack';prior=$prior;next=$next;backup=$backup;priorRunning=$false}
    [IO.Directory]::CreateDirectory($backup) | Out-Null
    foreach ($record in @($prior,$next)) {
        [IO.Directory]::CreateDirectory($record.configRoot) | Out-Null
        $scripts = Join-Path $record.installRoot 'tools\denbar'
        [IO.Directory]::CreateDirectory($scripts) | Out-Null
        foreach ($name in @('service.ps1','service-core.ps1','service-runtime.ps1','diagnose-recovery-acl.ps1')) {
            [IO.File]::WriteAllText((Join-Path $scripts $name), "throw 'Executed an unchecked deployment script.'")
        }
    }
    [IO.File]::WriteAllText($ledger,($prior | ConvertTo-Json -Compress))
    $originalJournal = $txn | ConvertTo-Json -Depth 6 -Compress
    [IO.File]::WriteAllText($journal,$originalJournal)
    $output = @(Test-DenbarRecoveryAcl -Data $data -InstallBase $base)
    Assert ($output[-1] -eq 'Recovery ACL checks passed.') 'Healthy prior, candidate and backup should pass.'
    Assert ([IO.File]::ReadAllText($journal) -ceq $originalJournal) 'Diagnostics must preserve the recovery journal.'
    foreach ($file in @($data,$ledger,$journal)) {
        Assert ($script:inspected.ContainsKey($file) -and $script:inspected[$file].private -and !$script:inspected[$file].recursive) "Expected a private, nonrecursive check at $file."
    }
    foreach ($record in @($prior,$next)) {
        Assert ($script:inspected.ContainsKey($record.installRoot) -and !$script:inspected[$record.installRoot].private -and $script:inspected[$record.installRoot].recursive) 'Both package trees need a recursive public ACL check.'
        Assert ($script:inspected.ContainsKey($record.configRoot) -and $script:inspected[$record.configRoot].private -and $script:inspected[$record.configRoot].recursive) 'Both configuration trees need recursive private ACL checks.'
    }
    Assert ($script:inspected.ContainsKey($backup) -and $script:inspected[$backup].private -and $script:inspected[$backup].recursive) 'The pending transaction backup needs a recursive private ACL check.'
    $script:refusal = $backup
    $errorText = ''
    try { Test-DenbarRecoveryAcl -Data $data -InstallBase $base | Out-Null } catch { $errorText = $_.Exception.Message }
    Assert ($errorText.Contains($backup) -and $errorText.Contains('test SID')) 'Preserve the actionable ACL error from the failing backup.'
    $script:refusal = ''

    $outside = Join-Path $fixture 'versions-sibling'
    [IO.Directory]::CreateDirectory($outside) | Out-Null
    foreach ($field in @('backup','next')) {
        $txn[$field] = if ($field -eq 'backup') { $outside } else { New-TestRecord 2 $outside }
        [IO.File]::WriteAllText($journal,($txn | ConvertTo-Json -Depth 6 -Compress))
        $script:inspected.Clear()
        $rejected = $false
        try { Test-DenbarRecoveryAcl -Data $data -InstallBase $base | Out-Null } catch { $rejected = $true }
        Assert ($rejected -and !$script:inspected.ContainsKey($outside)) "Reject an out-of-bounds $field before inspecting it."
        $txn[$field] = if ($field -eq 'backup') { $backup } else { $next }
    }
    [IO.File]::Delete($journal)
    $output = @(Test-DenbarRecoveryAcl -Data $data -InstallBase $base)
    Assert ($output[-1] -eq 'No pending recovery transaction.') 'The diagnostic must distinguish an empty journal from a pending upgrade.'
    Write-Output 'Recovery ACL diagnostic regressions passed.'
} finally {
    if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($fixture)) -ne $tempRoot -or
        [IO.Path]::GetFileName($fixture) -notmatch '^denbar-acl-diag-[a-f0-9]{32}$') { throw 'Unsafe ACL diagnostic fixture path.' }
    if (Test-Path -LiteralPath $fixture) { Remove-Item -LiteralPath $fixture -Force -Recurse }
}
