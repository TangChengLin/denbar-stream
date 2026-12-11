<# .SYNOPSIS Verify first-run management provisioning using isolated local configuration files. #>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../tools/denbar/service-core.ps1')
function Assert([bool]$condition,[string]$why) { if (-not $condition) { throw $why }; $script:checks++ }
function Refuses([scriptblock]$action) { try { & $action; return $false } catch { return $true } }
$checks = 0
$temp = [IO.Path]::GetTempPath()
$root = Join-Path $temp ('denbar-credentials-' + [guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($root) | Out-Null
$state = Join-Path $root 'sunshine_state.json'
$handoff = Join-Path $root 'denbar-management.json'
$utf8 = [Text.UTF8Encoding]::new($false)
try {
    Assert ((Get-DenbarManagementDigest 'Pass-test' '0123456789ABCDEF') -ceq '5C931294CB55615D8C0636D518AFB33579263EC2A0254461A7EDFD72AF07F02A') 'Digest must match util::hex of the native SHA-256 bytes.'
    [IO.File]::WriteAllText($state,'{"root":{"uniqueid":"old-host","named_devices":[{"uuid":"old-client"}]}}',$utf8)
    Assert (-not (Initialize-DenbarManagementCredentials $root -CheckOnly)) 'An unconfigured host must fail the read-only check.'
    Assert (@(Initialize-DenbarManagementCredentials $root).Count -eq 0) 'Provisioning must produce no secret output.'
    $user = Read-DenbarJson $handoff
    $record = Read-DenbarJson $state
    Assert ($record.root.uniqueid -ceq 'old-host' -and $record.root.named_devices[0].uuid -ceq 'old-client') 'Pairings and host identity must survive provisioning.'
    Assert ($record.password -ceq (Get-DenbarManagementDigest $user.password $record.salt) -and $record.username -ceq $user.username) 'Independent service credentials must authenticate.'
    Assert ($user.password.Length -ge 40 -and -not [IO.File]::ReadAllText($state).Contains($user.password)) 'Native state must contain only the salted verifier.'
    $hash = Get-DenbarSha256 $state
    Initialize-DenbarManagementCredentials $root
    Assert ((Get-DenbarSha256 $state) -ceq $hash) 'Retry must preserve valid credentials byte for byte.'
    [IO.File]::WriteAllText($state,'{}',$utf8)
    Initialize-DenbarManagementCredentials $root
    $record = Read-DenbarJson $state
    Assert ($record.password -ceq (Get-DenbarManagementDigest $user.password $record.salt)) 'An interrupted handoff must keep the same password.'
    [IO.File]::Delete($handoff)
    $hash = Get-DenbarSha256 $state
    Initialize-DenbarManagementCredentials $root
    Assert ((Get-DenbarSha256 $state) -ceq $hash -and -not [IO.File]::Exists($handoff)) 'An existing native account must retain its privately supplied password.'
    [IO.File]::WriteAllText($state,'{"username":"partly-configured"}',$utf8)
    Assert (Refuses { Initialize-DenbarManagementCredentials $root }) 'Partial existing credentials must fail closed.'
    [IO.File]::WriteAllText($state,'malformed',$utf8)
    Assert (Refuses { Initialize-DenbarManagementCredentials $root }) 'Malformed native state must never be overwritten.'
    [IO.File]::WriteAllText((Join-Path $root 'sunshine.conf'),"credentials_file = auth.json",$utf8)
    Initialize-DenbarManagementCredentials $root
    Assert ([IO.File]::Exists((Join-Path $root 'auth.json')) -and [IO.File]::ReadAllText($state) -ceq 'malformed') 'A separate configured credentials file must be honored.'
    Assert ((Read-DenbarJson $handoff).password -cne $user.password) 'Independently provisioned management accounts must use fresh randomness.'
    [IO.File]::WriteAllText((Join-Path $root 'sunshine.conf'),"log_path = denbar-management.json",$utf8)
    Assert (Refuses { Initialize-DenbarManagementCredentials $root }) 'The handoff must not double as a log.'
    [IO.File]::WriteAllText((Join-Path $root 'sunshine.conf'),"credentials_file = sunshine.log",$utf8)
    Assert (Refuses { Initialize-DenbarManagementCredentials $root }) 'The default maintenance log must never become the credential verifier.'
    $rsa = [Security.Cryptography.RSA]::Create(2048)
    try {
        $request = [Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=fixture',$rsa,[Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.RSASignaturePadding]::Pkcs1)
        $certificate = $request.CreateSelfSigned([DateTimeOffset]::UtcNow.AddMinutes(-1),[DateTimeOffset]::UtcNow.AddHours(1))
        $certPath = Join-Path $root 'host.crt'
        $der = $certificate.RawData
        $digest = [Security.Cryptography.SHA256]::Create()
        try { $pin = [BitConverter]::ToString($digest.ComputeHash($der)).Replace('-','') } finally { $digest.Dispose() }
        $pem = "-----BEGIN CERTIFICATE-----`n" + [Convert]::ToBase64String($der) + "`n-----END CERTIFICATE-----`n"
        [IO.File]::WriteAllText((Join-Path $root 'sunshine.conf'),'cert = host.crt # image override',$utf8)
        [IO.File]::WriteAllText($certPath,$pem,$utf8)
        Assert ((Get-DenbarHostCertificateFingerprint $root) -ceq $pin) 'An override must return the DER SHA-256 of the actual TLS certificate.'
        $exported = Join-Path $root 'public.pem'
        Assert ((Get-DenbarHostCertificateFingerprint $root -PublicCertificatePath $exported) -ceq $pin) 'Host identity export must return the fingerprint of the exact exported leaf.'
        $exportedDer = [IO.File]::ReadAllText($exported).Replace('-----BEGIN CERTIFICATE-----','').Replace('-----END CERTIFICATE-----','')
        Assert ([Convert]::ToBase64String([Convert]::FromBase64String($exportedDer)) -ceq [Convert]::ToBase64String($der)) 'Only the pinned public DER may be exported.'
        Assert (Refuses { Get-DenbarHostCertificateFingerprint $root -PublicCertificatePath $exported }) 'Export must not overwrite an existing file.'
        [IO.Directory]::CreateDirectory((Join-Path $root 'credentials')) | Out-Null
        [IO.File]::Move($certPath,(Join-Path $root 'credentials/cacert.pem'))
        [IO.File]::WriteAllText((Join-Path $root 'sunshine.conf'),'',$utf8)
        Assert ((Get-DenbarHostCertificateFingerprint $root) -ceq $pin) 'Default host TLS certificate must have the same fingerprint.'
        [IO.File]::WriteAllText((Join-Path $root 'sunshine.conf'),'cert = ../outside.pem',$utf8)
        Assert (Refuses { Get-DenbarHostCertificateFingerprint $root }) 'Fingerprint lookup must reject outside paths.'
        $certificate.Dispose()
    } finally { $rsa.Dispose() }
    Write-Output "Offline credential checks passed: $checks"
} finally {
    if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($root)) -ine $temp.TrimEnd('\','/')) { throw 'Invalid credential fixture boundary.' }
    Remove-Item -LiteralPath $root -Recurse -Force
}
