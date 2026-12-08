<# .SYNOPSIS Embed the shared native preflight and the PowerShell functions it calls into a WiX Binary. #>
param([Parameter(Mandatory=$true)][string]$SourceRoot,[Parameter(Mandatory=$true)][string]$Output)
$ErrorActionPreference = 'Stop'
$definitions = @{}
foreach ($module in 'service-core.ps1','service-runtime.ps1') {
    $path = Join-Path $SourceRoot "tools/denbar/$module"
    $ast = [ScriptBlock]::Create([IO.File]::ReadAllText($path)).Ast
    foreach ($statement in $ast.EndBlock.Statements) {
        if ($statement -is [System.Management.Automation.Language.FunctionDefinitionAst]) {
            $definitions[$statement.Name] = $statement
        }
    }
}
$preflight = [IO.File]::ReadAllText((Join-Path $SourceRoot 'src_assets/windows/misc/service/install-preflight.ps1'))
$pending = [Collections.Generic.Queue[object]]::new()
$pending.Enqueue([ScriptBlock]::Create($preflight).Ast)
$included = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
$program = [Text.StringBuilder]::new()
[void]$program.AppendLine('$ErrorActionPreference = ''Stop''')
[void]$program.AppendLine('$env:PSModulePath = Join-Path $PSHOME ''Modules''')
while ($pending.Count) {
    $ast = $pending.Dequeue()
    $calls = $ast.FindAll({ param($node) $node -is [System.Management.Automation.Language.CommandAst] }, $true)
    foreach ($call in $calls) {
        $name = $call.GetCommandName()
        if ($name -like '*-Denbar*' -and $included.Add($name)) {
            if (!$definitions.ContainsKey($name)) { throw "Missing installer preflight function $name" }
            [void]$program.AppendLine($definitions[$name].Extent.Text)
            $pending.Enqueue($definitions[$name])
        }
    }
}
[void]$program.AppendLine('& {')
[void]$program.AppendLine($preflight)
[void]$program.AppendLine('} -InstallRoot $env:DENBAR_MSI_INSTALL_ROOT -HelpersLoaded -AllowRunning:($env:DENBAR_MSI_ALLOW_RUNNING -ceq ''1'')')
$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($program.ToString()))
if ($encoded.Length -gt 31000) { throw 'The embedded PowerShell preflight exceeds the Windows command-line limit.' }
$template = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'install-preflight.js.in'))
[IO.File]::WriteAllText($Output, $template.Replace('@COMMAND@',$encoded), [Text.Encoding]::ASCII)
