<# .SYNOPSIS Check the local administrator's direct desktop request construction and TLS pin validation. #>
$ErrorActionPreference = 'Stop'
$scriptPath = Join-Path $PSScriptRoot '../../tools/denbar/direct-desktop.ps1'
if (!(Test-Path -LiteralPath $scriptPath)) { throw 'The package lacks the direct desktop administrator command.' }
. $scriptPath

function Assert([bool]$condition,[string]$reason) { if (!$condition) { throw $reason } }
function Refuses([scriptblock]$action) { try { & $action | Out-Null; return $false } catch { return $true } }

# Use the real access policy with synthetic descriptors so the fixtures do not need elevation.
. (Join-Path $PSScriptRoot '../../tools/denbar/service-runtime.ps1')
$inspected = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
$badAclPath = ''
function Test-DenbarWindowsProtection([string]$Path,[bool]$Private,[bool]$Recurse=$true) {
    $null = $inspected.Add($Path)
    $sddl = 'O:BAG:SYD:P(A;;FA;;;SY)(A;;FA;;;BA)'
    if ($Path.EndsWith('denbar-management.json')) { $sddl += '(A;;FR;;;S-1-5-80-1271156088-381130952-427989999-1908317318-240213649)' }
    if ($Path -ieq $badAclPath) { $sddl += '(A;;FW;;;BU)' }
    $acl = [Security.AccessControl.FileSecurity]::new()
    $acl.SetSecurityDescriptorSddlForm($sddl)
    Assert-DenbarAccessPolicy $acl $Private @(Get-DenbarPrivateReaders $Path) $false $Path
}

$root = Join-Path ([IO.Path]::GetTempPath()) ('direct-desktop-lock-' + [guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($root) | Out-Null
$lock = Open-DenbarDeploymentLock $root
try {
    $busy = ''
    try { Invoke-DenbarManagedDesktop -Data $root -Install $root -Action HostIdentity } catch { $busy = $_.Exception.Message }
    Assert ($busy.Contains('holds the machine lock')) 'An upgrade in progress must prevent using a stale host identity or credential.'
} finally {
    $lock.Dispose()
    [IO.File]::Delete((Join-Path $root 'install.lock'))
    [IO.Directory]::Delete($root)
}

$rsa = [Security.Cryptography.RSA]::Create(2048)
$file = [IO.Path]::GetTempFileName()
try {
    $template = [Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=local-test',$rsa,[Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.RSASignaturePadding]::Pkcs1)
    $generated = $template.CreateSelfSigned([DateTimeOffset]::UtcNow.AddMinutes(-1),[DateTimeOffset]::UtcNow.AddHours(1))
    # Schannel on Windows PowerShell needs a key usable by the TLS provider.
    $cert = [Security.Cryptography.X509Certificates.X509Certificate2]::new($generated.Export('Pfx'))
    $generated.Dispose()
    $sha = [Security.Cryptography.SHA256]::Create()
    try { $pin = [BitConverter]::ToString($sha.ComputeHash($cert.RawData)).Replace('-','') } finally { $sha.Dispose() }
    $pem = "-----BEGIN CERTIFICATE-----`n" + [Convert]::ToBase64String($cert.RawData) + "`n-----END CERTIFICATE-----`n"
    [IO.File]::WriteAllText($file,$pem)
    $old = New-DenbarDesktopBody Grant $pin.ToLowerInvariant()
    Assert ($old.action -ceq 'grant' -and $old.fingerprint -ceq $pin -and !$old.ContainsKey('certificate')) 'Grant by fingerprint must leave an existing client certificate on the host.'
    $new = New-DenbarDesktopBody Grant $pin $file
    Assert ($new.certificate -ceq $pem) 'A newly enrolled client needs its public certificate.'
    $revoked = New-DenbarDesktopBody Revoke $pin
    Assert ($revoked.action -ceq 'revoke' -and !$revoked.ContainsKey('certificate')) 'Revoke must address a single fingerprint.'
    Assert (Refuses { New-DenbarDesktopBody Grant 'RK3576' }) 'Names do not identify a trusted certificate.'
    Assert (Refuses { New-DenbarDesktopBody Revoke $pin $file }) 'Revoke must refuse enrollment input.'
    [IO.File]::WriteAllText($file,$pem + '-----BEGIN PRIVATE KEY-----')
    Assert (Refuses { New-DenbarDesktopBody Grant $pin $file }) 'Never submit any file containing private material.'

    $callback = Get-DenbarLeafValidator $pin
    $policy = [Net.Security.SslPolicyErrors]::RemoteCertificateChainErrors
    Assert ($callback.Invoke($null,$cert,$null,$policy)) 'The actual pinned self-signed leaf must authenticate.'
    Assert (!($callback.Invoke($null,$null,$null,$policy))) 'A missing certificate must fail validation.'
    $wrong = Get-DenbarLeafValidator ('0' * 64)
    Assert (!($wrong.Invoke($null,$cert,$null,[Net.Security.SslPolicyErrors]::None))) 'A different leaf must fail even if the OS trusts it.'
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0)
    $listener.Start()
    $port = $listener.LocalEndpoint.Port
    $install = Join-Path $root 'installed'
    $config = Join-Path $install 'config'
    [IO.Directory]::CreateDirectory($config) | Out-Null
    [IO.File]::WriteAllText((Join-Path $config 'sunshine.conf'),'cert = host.pem')
    [IO.File]::WriteAllText((Join-Path $config 'host.pem'),$pem)
    [IO.File]::WriteAllText((Join-Path $config 'denbar-management.json'),'{"username":"test","password":"test"}')
    $record = @{ schemaVersion = 2; installRoot = $install; configRoot = $config; wrapper = (Join-Path $install 'tools/sunshinesvc.exe'); basePort = $port-1 }
    [IO.File]::WriteAllText((Join-Path $root 'deployment.json'),($record | ConvertTo-Json))
    foreach ($path in @($root,(Join-Path $root 'deployment.json'),$config,(Join-Path $config 'sunshine.conf'),(Join-Path $config 'host.pem'),(Join-Path $config 'denbar-management.json'))) {
        $badAclPath = $path
        $errorMessage = ''
        try { Invoke-DenbarManagedDesktop $root $install Grant $pin } catch { $errorMessage = $_.Exception.Message }
        Assert ($errorMessage.Contains("Path=[$path]")) "A writable $path must stop the operation before credentials are sent."
    }
    $badAclPath = ''
    $server = [powershell]::Create()
    $serve = {
        param($Listener,$Certificate)
        $ErrorActionPreference = 'Stop'
        foreach ($step in 0..2) {
            $peer = $Listener.AcceptTcpClient()
            try {
                $ssl = [Net.Security.SslStream]::new($peer.GetStream())
                $ssl.AuthenticateAsServer($Certificate,$false,[Security.Authentication.SslProtocols]::Tls12,$false)
                $reader = [IO.StreamReader]::new($ssl)
                $line = $reader.ReadLine()
                $headers = @{}
                while ($header = $reader.ReadLine()) {
                    $key,$value = $header -split ': ',2
                    $headers[$key] = $value
                }
                if ($headers['Authorization'] -cne 'Basic dGVzdDp0ZXN0') { throw 'Missing loopback authentication.' }
                $status = '200 OK'
                $data = '{"csrf_token":"fixture-token"}'
                if ($step -eq 0) {
                    if ($line -cne 'GET /api/csrf-token HTTP/1.1') { throw 'Expected authenticated token request.' }
                } else {
                    if ($line -cne 'POST /api/denbar/direct-desktop HTTP/1.1' -or $headers['X-CSRF-Token'] -cne 'fixture-token' -or $headers['Content-Type'] -cne 'application/json') { throw 'Expected authenticated JSON mutation with token.' }
                    $body = [char[]]::new([int]$headers['Content-Length'])
                    if ($reader.ReadBlock($body,0,$body.Length) -ne $body.Length -or (($body -join '') | ConvertFrom-Json).action -cne 'grant') { throw 'Missing request body.' }
                    $data = '{"status":true,"clientUuid":"test-uuid"}'
                    if ($step -eq 2) { $status='409 Conflict'; $data='{"error":"conflicting trust, pairing operation or active session"}' }
                }
                $bytes = [Text.Encoding]::ASCII.GetBytes("HTTP/1.1 $status`r`nContent-Length: $($data.Length)`r`nConnection: close`r`n`r`n$data")
                $ssl.Write($bytes,0,$bytes.Length)
                $ssl.Flush()
            } finally { $peer.Dispose() }
        }
    }
    try {
        $server.AddScript($serve.ToString()).AddArgument($listener).AddArgument($cert) | Out-Null
        $running = $server.BeginInvoke()
        Assert ((Invoke-DenbarManagedDesktop $root $install HostIdentity) -ceq $pin) 'HostIdentity must read the actual active host certificate.'
        Assert (Refuses { Invoke-DenbarManagedDesktop $root (Join-Path $root 'stale') HostIdentity }) 'Running the command from an old installed version must fail.'
        $reply = Invoke-DenbarManagedDesktop $root $install Grant $pin
        Assert ($reply.status -and $reply.clientUuid -ceq 'test-uuid') 'Grant must load the active credentials and pin, obtain a CSRF token, and return the server result.'
        $failure = ''
        try { Invoke-DenbarDesktopRequest $port $pin 'dGVzdDp0ZXN0' 'fixture-token' ($old | ConvertTo-Json -Compress) } catch { $failure = $_.Exception.Message }
        Assert ($failure.Contains('409') -and $failure.Contains('conflicting trust')) 'A host conflict must reach the operator with HTTP status and reason.'
        $server.EndInvoke($running)
    } catch {
        if ($running -and $running.AsyncWaitHandle.WaitOne(500)) { $server.EndInvoke($running) }
        throw
    } finally { $listener.Stop(); $server.Dispose() }
    $cert.Dispose()
    Write-Output 'Direct desktop administrator checks passed.'
} finally {
    $rsa.Dispose()
    [IO.File]::Delete($file)
    if ([IO.Directory]::Exists($root)) {
        if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($root)) -ine [IO.Path]::GetTempPath().TrimEnd('\','/')) { throw 'Invalid direct desktop fixture directory.' }
        Remove-Item -LiteralPath $root -Recurse -Force
    }
}
