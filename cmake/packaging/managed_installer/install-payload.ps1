<# .SYNOPSIS Check and unpack the embedded ZIP in NSIS's restricted plugin directory, then use the managed transaction. #>
param(
    [Parameter(Mandatory=$true)][string]$WorkingDirectory,
    [Parameter(Mandatory=$true)][ValidatePattern('^[0-9a-fA-F]{64}$')][string]$ExpectedSha256,
    [ValidateSet('Install','Rollback','Recover')][string]$Action='Install',
    [switch]$AllowStop,
    [string]$ConfigSource=$env:DENBAR_INSTALLER_CONFIG_SOURCE
)
$ErrorActionPreference='Stop'
$env:PSModulePath=[IO.Path]::Combine($PSHOME,'Modules')
$status=1
$previousDirectory=[Environment]::CurrentDirectory
try {
    # WinPS Add-Type invokes the .NET compiler from the process working directory,
    # which can differ from the PowerShell provider location when called directly.
    $WorkingDirectory=(Get-Item -LiteralPath $WorkingDirectory -ErrorAction Stop).FullName
    [Environment]::CurrentDirectory=$PSHOME
    $archive=Join-Path $WorkingDirectory 'payload.zip'
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $ExpectedSha256) {
        throw 'The embedded distribution failed its SHA-256 check.'
    }
    $payload=Join-Path $WorkingDirectory 'payload'
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($archive,$payload)
    $manifests=@(Get-ChildItem -LiteralPath $payload -Filter denbar-package.json -Recurse -File)
    if ($manifests.Count -ne 1) { throw 'The embedded ZIP must contain one package inventory.' }
    $root=$manifests[0].DirectoryName
    $service=Join-Path $root 'tools/denbar/service.ps1'
    $output=& $service -Action $Action -PackageRoot $root -AllowStop:$AllowStop -ConfigSource $ConfigSource -NoElevation -FromSingleFileInstaller
    $code=$LASTEXITCODE
    $result=($output -join [Environment]::NewLine) | ConvertFrom-Json
    if ($code -ne 0 -or !$result.success) { throw $result.error }
    $message=if($result.kind){ "$Action completed ($($result.kind))." } else { "$Action completed." }
    $status=0
} catch {
    $message=$_.Exception.Message
} finally {
    [Environment]::CurrentDirectory=$previousDirectory
}
# The installer displays this message even when the PowerShell window is hidden.
[IO.File]::WriteAllText((Join-Path $WorkingDirectory 'result.txt'),$message,[Text.Encoding]::Unicode)
exit $status
