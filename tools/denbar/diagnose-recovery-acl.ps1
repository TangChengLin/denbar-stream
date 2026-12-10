<# .SYNOPSIS Report the first ACL blocking a pending managed recovery, without running the transaction. #>
$ErrorActionPreference = 'Stop'
# Load deployment code only from the operator's diagnostic package.
$env:PSModulePath = [IO.Path]::Combine($PSHOME, 'Modules')
. (Join-Path $PSScriptRoot 'service-core.ps1')
. (Join-Path $PSScriptRoot 'service-runtime.ps1')

## @brief Check the recovery ledger, registered version trees, and active backup without running recovery.
## @param Data Protected DenbarStream deployment metadata directory.
## @param InstallBase Parent directory containing managed version trees.
## @return A completion message; access policy failures throw with the object's path.
function Test-DenbarRecoveryAcl([string]$Data, [string]$InstallBase) {
    $Data = Get-DenbarPath $Data
    $InstallBase = Get-DenbarPath $InstallBase
    $ledgerPath = Join-Path $Data 'deployment.json'
    $journalPath = Join-Path $Data 'transaction.json'
    if (-not (Test-Path -LiteralPath $Data)) { return 'No pending recovery transaction.' }

    # Establish ownership and write protection before using any recorded paths or reader SIDs.
    Test-DenbarWindowsProtection $Data $false $false
    $ledgerExists = Test-Path -LiteralPath $ledgerPath
    if ($ledgerExists) { Test-DenbarWindowsProtection $ledgerPath $false $false }
    if (-not (Test-Path -LiteralPath $journalPath)) { return 'No pending recovery transaction.' }
    Test-DenbarWindowsProtection $journalPath $false $false
    $ledger = Read-DenbarJson $ledgerPath
    $journal = Read-DenbarJson $journalPath
    if ($journal.schemaVersion -ne 1 -or $journal.id -notmatch '^[0-9a-f]{32}$') { throw 'Invalid recovery journal.' }
    $states = @($ledger, $journal.prior, $journal.next)
    # The factory initializes the same reader SID list as Recover. No backend operation runs.
    $null = New-DenbarWindowsBackend $states 47989 '' $journal.staleDeployment
    Test-DenbarWindowsProtection $Data $true $false
    if ($ledgerExists) { Test-DenbarWindowsProtection $ledgerPath $true $false }
    Test-DenbarWindowsProtection $journalPath $true $false

    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($state in $states) {
        if (-not $state) { continue }
        $root = Get-DenbarManagedRoot $state $InstallBase
        if (-not $seen.Add($root)) { continue }
        if ($root -ieq $journal.staleDeployment.installRoot -and -not (Test-Path -LiteralPath $root)) { continue }
        Test-DenbarWindowsProtection $root $false
        if (Test-Path -LiteralPath $state.configRoot) { Test-DenbarWindowsProtection $state.configRoot $true }
    }
    if ($journal.operation -ne 'uninstall') {
        $backup = Get-DenbarPath $journal.backup
        if (-not (Test-DenbarWithin $backup (Join-Path $Data 'backups'))) {
            throw 'Recovery backup escaped the protected data root.'
        }
        Test-DenbarWindowsProtection $backup $true
    }
    'Recovery ACL checks passed.'
}

if ($MyInvocation.InvocationName -eq '.') { return }
try {
    $dataRoot = Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'DenbarStream'
    $installRoot = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'DenbarStream'
    Test-DenbarRecoveryAcl -Data $dataRoot -InstallBase $installRoot
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
}
