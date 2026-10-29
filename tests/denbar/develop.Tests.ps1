<# .SYNOPSIS Verify complete CPack staging and real TCP/UDP conflict rejection without starting Sunshine. #>
[CmdletBinding()]
param([string]$PackagePath)
$ErrorActionPreference='Stop'
$env:PSModulePath=Join-Path $PSHOME 'Modules'
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
. (Join-Path $repo 'tools/denbar/develop.ps1')
if (-not $PackagePath) { $name=(Get-Content -LiteralPath (Join-Path $repo 'cmake-build-denbar-release/dist/latest-package.txt') -Raw).Trim(); $PackagePath=Join-Path $repo ('cmake-build-denbar-release/dist/'+$name) }
$zip=(Resolve-Path -LiteralPath $PackagePath).Path
$digest=(Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
$stage=Join-Path $repo ('.superpowers/stage-validation-'+[guid]::NewGuid().ToString('N'))
Expand-Archive -LiteralPath $zip -DestinationPath $stage
$checks=0
if(Test-DenbarStage $zip $stage $digest){throw 'Unmarked interrupted stage was accepted'};$checks++
[IO.File]::WriteAllText((Join-Path $stage '.denbar-stage.sha256'),$digest,[Text.Encoding]::ASCII)
if(-not(Test-DenbarStage $zip $stage $digest)){throw 'Complete stage was rejected'};$checks++
$dll=Get-ChildItem -LiteralPath $stage -Filter zlib1.dll -Recurse -File | Select-Object -First 1
$original=[IO.File]::ReadAllBytes($dll.FullName)
$changed=[byte[]]$original.Clone();$changed[0]=$changed[0] -bxor 1
[IO.File]::WriteAllBytes($dll.FullName,$changed)
if(Test-DenbarStage $zip $stage $digest){throw 'Same-length corrupt file was accepted'};$checks++
[IO.File]::WriteAllBytes($dll.FullName,$original)
if(-not(Test-DenbarStage $zip $stage $digest)){throw 'Restored stage was rejected'};$checks++
Assert-DenbarIdle;$checks++
$udp=[Net.Sockets.UdpClient]::new(47998)
try {$rejected=$false;try {Assert-DenbarIdle} catch {$rejected=$true};if(-not $rejected){throw 'Occupied UDP port was not rejected'};$checks++} finally {$udp.Dispose()}
Assert-DenbarIdle;$checks++
$tcp=[Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,47989);$tcp.Start()
try {$rejected=$false;try {Assert-DenbarIdle} catch {$rejected=$true};if(-not $rejected){throw 'Occupied TCP port was not rejected'};$checks++} finally {$tcp.Stop()}
Assert-DenbarIdle;$checks++
Write-Output ('Workflow staging and real port checks passed: '+$checks)

Write-Output ('Validated stage retained for inspection: '+$stage)
