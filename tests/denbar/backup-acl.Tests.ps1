<# .SYNOPSIS Verify backup ACL checks using only a newly-created, bounded test directory. #>
$ErrorActionPreference = 'Stop'
$env:PSModulePath = Join-Path $PSHOME 'Modules'
. (Join-Path $PSScriptRoot '..\..\tools\denbar\verify-install.ps1')
$workspace = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$testParent = Join-Path $workspace '.superpowers\sdd\2026-10-27-denbar-stream-server-plan'
$fixture = [IO.Path]::GetFullPath((Join-Path $testParent ('backup-acl-' + [guid]::NewGuid().ToString('N'))))
if (-not $fixture.StartsWith($testParent + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Invalid fixture boundary.' }
$identity = [Security.Principal.WindowsIdentity]::GetCurrent().User
$users = [Security.Principal.SecurityIdentifier]::new('S-1-5-32-545')
function Set-PrivateTestAcl {
    <# .SYNOPSIS Restrict only the generated test path to the current test identity. #>
    param([string]$Path)
    if (-not ($Path -eq $fixture -or $Path.StartsWith($fixture + '\', [StringComparison]::OrdinalIgnoreCase))) { throw 'ACL target escaped fixture.' }
    $acl = Get-Acl -LiteralPath $Path
    $acl.SetAccessRuleProtection($true, $false)
    foreach ($rule in @($acl.Access)) { [void]$acl.RemoveAccessRuleSpecific($rule) }
    $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($identity, 'FullControl', 'ContainerInherit, ObjectInherit', 'None', 'Allow'))
    Set-Acl -LiteralPath $Path -AclObject $acl
}
function Assert-BackupRejected {
    <# .SYNOPSIS Require the real backup evidence reader to reject an unsafe fixture. #>
    param([string]$Message)
    $failed = $false
    try { Get-DenbarBackupEvidence $fixture | Out-Null } catch { $failed = $true }
    if (-not $failed) { throw $Message }
}
try {
    New-Item -ItemType Directory -Path $fixture | Out-Null
    Set-PrivateTestAcl $fixture
    Set-Content -LiteralPath (Join-Path $fixture 'visible.txt') -Value 'test-only'
    $hidden = Join-Path $fixture 'hidden-key.fixture'
    Set-Content -LiteralPath $hidden -Value 'test-only'
    (Get-Item -LiteralPath $hidden).Attributes = 'Hidden'
    $acl = Get-Acl -LiteralPath $hidden
    $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($users, 'Read', 'Allow'))
    Set-Acl -LiteralPath $hidden -AclObject $acl
    Assert-BackupRejected 'A hidden credential fixture with broad read access must be rejected.'
    $acl.RemoveAccessRuleAll([Security.AccessControl.FileSystemAccessRule]::new($users, 'Read', 'Allow'))
    Set-Acl -LiteralPath $hidden -AclObject $acl
    $child = Join-Path $fixture 'child'
    New-Item -ItemType Directory -Path $child | Out-Null
    $acl = Get-Acl -LiteralPath $child
    $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($users, 'Delete', 'Allow'))
    Set-Acl -LiteralPath $child -AclObject $acl
    Assert-BackupRejected 'An intermediate directory that Users can delete must be rejected.'
    $acl.RemoveAccessRuleAll([Security.AccessControl.FileSystemAccessRule]::new($users, 'Delete', 'Allow'))
    Set-Acl -LiteralPath $child -AclObject $acl
    $evidence = Get-DenbarBackupEvidence $fixture
    if ($evidence.files.Count -ne 2) { throw 'Hidden files must be included in the backup hash inventory.' }
    Write-Output 'Backup ACL regression checks passed: 3'
} finally {
    $resolved = [IO.Path]::GetFullPath($fixture)
    if (-not $resolved.StartsWith($testParent + '\backup-acl-', [StringComparison]::OrdinalIgnoreCase)) { throw 'Unsafe fixture cleanup target.' }
    if (Test-Path -LiteralPath $resolved) { Remove-Item -LiteralPath $resolved -Recurse -Force }
}
