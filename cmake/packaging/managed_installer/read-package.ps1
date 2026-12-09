<# .SYNOPSIS Read the build identity and check the standalone installer handoff without executing ZIP content. #>
param([Parameter(Mandatory=$true)][string]$PackagePath)
$ErrorActionPreference='Stop'
$env:PSModulePath=[IO.Path]::Combine($PSHOME,'Modules')
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip=[IO.Compression.ZipFile]::OpenRead($PackagePath)
try {
    $inventory=@($zip.Entries | Where-Object { $_.Name -ceq 'denbar-package.json' })
    if ($inventory.Count -ne 1) { throw 'The Windows ZIP must contain exactly one package inventory.' }
    $reader=[IO.StreamReader]::new($inventory[0].Open())
    try { $manifest=$reader.ReadToEnd() | ConvertFrom-Json } finally { $reader.Dispose() }
    if ($manifest.schemaVersion -ne 1 -or $manifest.serviceName -cne 'denbar-stream' -or $manifest.build.sourceCommit -cnotmatch '^[a-f0-9]{40}$') {
        throw 'The Windows ZIP has no valid Denbar build identity.'
    }
    $prefix=$inventory[0].FullName.Substring(0,$inventory[0].FullName.Length-$inventory[0].Name.Length)
    $service=$zip.GetEntry($prefix+'tools/denbar/service.ps1')
    if (!$service) { throw 'The managed service entry is missing.' }
    $reader=[IO.StreamReader]::new($service.Open())
    try { $entry=[ScriptBlock]::Create($reader.ReadToEnd()).Ast } finally { $reader.Dispose() }
    if ($entry.ParamBlock.Parameters.Name.VariablePath.UserPath -notcontains 'FromSingleFileInstaller') {
        throw 'Rebuild the ZIP with standalone installer support before packaging it.'
    }
    $suffix=if($manifest.build.sourceDirty){'-dirty'}else{''}
    Write-Output ($manifest.build.sourceCommit+$suffix)
} finally { $zip.Dispose() }
