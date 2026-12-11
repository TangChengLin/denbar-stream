<#
.SYNOPSIS
Grant or revoke desktop access for one client certificate on the active managed Windows host.
.DESCRIPTION
HostIdentity prints the local TLS leaf SHA-256 and can export the public leaf for first use.
Grant accepts a fingerprint for an existing client, or also a public PEM for a new client.
The request uses local credentials, a pinned loopback TLS connection and a CSRF token.
#>
[CmdletBinding()]
param(
    [ValidateSet('HostIdentity','Grant','Revoke')][string]$Action,
    [string]$Fingerprint,
    [string]$CertificatePath,
    [string]$HostCertificatePath,
    [PSCredential]$Credential
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'service-core.ps1')
. (Join-Path $PSScriptRoot 'service-runtime.ps1')

## @brief Build a single-client operation and reject files containing anything other than a public certificate.
function New-DenbarDesktopBody([string]$Operation,[string]$Pin,[string]$File) {
    if ($Pin -notmatch '\A[0-9A-Fa-f]{64}\z') { throw 'Fingerprint must be 64 hexadecimal digits of the client certificate DER SHA-256.' }
    $body = @{ action = $Operation.ToLowerInvariant(); fingerprint = $Pin.ToUpperInvariant() }
    if ($File) {
        if ($Operation -ne 'Grant') { throw 'CertificatePath is only used for Grant.' }
        $path = Get-DenbarPath ($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($File))
        if ((Get-Item -LiteralPath $path).Length -gt 16384) { throw 'Expected one public client certificate, at most 16 KiB.' }
        $pem = [IO.File]::ReadAllText($path)
        if ($pem -cnotmatch '\A\s*-----BEGIN CERTIFICATE-----\s+[A-Za-z0-9+/=\s]+?\s+-----END CERTIFICATE-----\s*\z') { throw 'CertificatePath must contain only one public PEM certificate.' }
        $body.certificate = $pem
    }
    return $body
}

## @brief Create a per-request TLS validator that works on networking threads in Windows PowerShell 5.1.
function Get-DenbarLeafValidator([string]$Pin) {
    if (-not ('Denbar.DirectDesktopTls' -as [type])) {
        $originalDirectory = [Environment]::CurrentDirectory
        try {
            [Environment]::CurrentDirectory = $PSHOME
            Add-Type -TypeDefinition @'
using System;
using System.Net.Security;
using System.Security.Cryptography;

namespace Denbar {
    public static class DirectDesktopTls {
        public static RemoteCertificateValidationCallback Pin(string expected) {
            return (sender, leaf, chain, errors) => {
                if (leaf == null) return false;
                using (var sha = SHA256.Create()) {
                    return BitConverter.ToString(sha.ComputeHash(leaf.GetRawCertData())).Replace("-", "") == expected;
                }
            };
        }
    }
}
'@
        } finally { [Environment]::CurrentDirectory = $originalDirectory }
    }
    return [Denbar.DirectDesktopTls]::Pin($Pin)
}

## @brief Send a pinned HTTPS request to the local media service and return its JSON result.
function Invoke-DenbarDesktopRequest([int]$Port,[string]$HostPin,[string]$Basic,[string]$Token,[string]$Json) {
    $resource = if ($Json) { '/api/denbar/direct-desktop' } else { '/api/csrf-token' }
    $req = [Net.HttpWebRequest]::Create("https://127.0.0.1:$Port$resource")
    $req.ServerCertificateValidationCallback = Get-DenbarLeafValidator $HostPin
    $req.Proxy = $null
    $req.AllowAutoRedirect = $false
    $req.KeepAlive = $false
    $req.Timeout = 10000
    $req.ReadWriteTimeout = 10000
    $req.Headers['Authorization'] = 'Basic ' + $Basic
    $response = $null
    try {
        if ($Json) {
            $req.Method = 'POST'
            $req.Headers['X-CSRF-Token'] = $Token
            $req.ContentType = 'application/json'
            $bytes = [Text.Encoding]::UTF8.GetBytes($Json)
            $req.ContentLength = $bytes.Length
            $stream = $req.GetRequestStream()
            try { $stream.Write($bytes,0,$bytes.Length) } finally { $stream.Dispose() }
        }
        try { $response = $req.GetResponse() }
        catch [Net.WebException] { if (!$_.Exception.Response) { throw }; $response = $_.Exception.Response }
        $reader = [IO.StreamReader]::new($response.GetResponseStream())
        try { $content = $reader.ReadToEnd() } finally { $reader.Dispose() }
        $status = [int]$response.StatusCode
        if ($status -ne 200) {
            $code = ''
            try { $code = ($content | ConvertFrom-Json).error } catch { }
            if ($code -cnotmatch '\A[a-zA-Z0-9_ ,;.-]{1,160}\z') { $code = 'request_failed' }
            throw "Denbar $resource returned HTTP $status ($code)."
        }
        return $content | ConvertFrom-Json
    } finally {
        if ($response) { $response.Dispose() }
        $req.Abort()
    }
}

## @brief Serialize desktop administration with deployment changes and target the active protected configuration.
function Invoke-DenbarManagedDesktop([string]$Data,[string]$Install,[string]$Action,[string]$Fingerprint,
                                     [string]$CertificatePath,[string]$HostCertificatePath,[PSCredential]$Credential) {
    # The ledger may legitimately be readable by the deployment operator. Establish
    # its integrity independently of all paths or reader SIDs stored inside it.
    Test-DenbarWindowsProtection $Data $false $false
    $lockPath = Join-Path $Data 'install.lock'
    if (Test-Path -LiteralPath $lockPath) { Test-DenbarWindowsProtection $lockPath $false $false }
    $lock = Open-DenbarDeploymentLock $Data
    try {
        if (Test-Path -LiteralPath (Join-Path $data 'transaction.json')) { throw 'Complete or recover the pending deployment before managing desktop access.' }
        $ledger = Join-Path $Data 'deployment.json'
        if (!(Test-Path -LiteralPath $ledger -PathType Leaf)) { throw 'No managed deployment was found.' }
        Test-DenbarWindowsProtection $ledger $false $false
        $state = Read-DenbarJson $ledger
        if ((Get-DenbarManagedRoot $state ([IO.Path]::GetDirectoryName($install))) -ine $install) {
            throw 'Run direct-desktop.ps1 from the active deployment installRoot.'
        }
        if ($Action -eq 'HostIdentity') {
            if ($CertificatePath -or $Fingerprint -or $Credential) { throw 'HostIdentity accepts only the optional HostCertificatePath.' }
            return Get-DenbarHostCertificateFingerprint $state.configRoot -PublicCertificatePath $HostCertificatePath -RequireWindowsProtection
        }
        if ($HostCertificatePath) { throw 'HostCertificatePath is only used for HostIdentity.' }
        $pin = Get-DenbarHostCertificateFingerprint $state.configRoot -RequireWindowsProtection
        $body = New-DenbarDesktopBody $Action $Fingerprint $CertificatePath
        $port = [int]$state.basePort
        if ($port -lt 1029 -or $port -gt 65514) { throw 'Invalid basePort in deployment record.' }
        if ($Credential) {
            $account = $Credential.UserName
            $password = $Credential.GetNetworkCredential().Password
        } else {
            $handoff = Join-Path $state.configRoot 'denbar-management.json'
            if (Test-Path -LiteralPath $handoff) {
                Test-DenbarWindowsProtection $handoff $true $false
                $secret = Read-DenbarJson $handoff
            } else { $secret = $null }
            if (!$secret.username -or !$secret.password) { throw 'No local management password handoff. Pass -Credential (Get-Credential) for the existing administrator.' }
            $account = $secret.username
            $password = $secret.password
        }
        $basic = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($account + ':' + $password))
        $csrf = (Invoke-DenbarDesktopRequest ($port+1) $pin $basic).csrf_token
        if (!$csrf) { throw 'The local management service did not return a CSRF token.' }
        $result = Invoke-DenbarDesktopRequest ($port+1) $pin $basic $csrf ($body | ConvertTo-Json -Compress)
        if ($result.status -ne $true -or $result.clientUuid -isnot [string] -or ($Action -eq 'Grant' -and !$result.clientUuid)) {
            throw 'Unexpected direct desktop response. Verify the active service was upgraded.'
        }
        return $result
    } finally { $lock.Dispose() }
}

if ($MyInvocation.InvocationName -eq '.') { return }
if (!$Action) { throw 'Specify -Action HostIdentity, Grant or Revoke.' }
$data = Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'DenbarStream'
$install = Get-DenbarPath ([IO.Path]::Combine($PSScriptRoot,'..','..'))
Invoke-DenbarManagedDesktop -Data $data -Install $install -Action $Action -Fingerprint $Fingerprint `
    -CertificatePath $CertificatePath -HostCertificatePath $HostCertificatePath -Credential $Credential
