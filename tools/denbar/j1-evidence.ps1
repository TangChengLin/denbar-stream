<#
.SYNOPSIS
Cross-check a local managed Windows media service for J1 without modifying it.
.DESCRIPTION
Use only on the Windows host. The only HTTP operation is public GET /serverinfo.
An optional expected peer must have an established connection to the same process.
Public enrollment fields are hidden by default. No credential or private key is needed.
#>
[CmdletBinding()]
param(
    [string]$AssetId,
    [string]$MediaIPv4,
    [string]$BoxIPv4,
    [switch]$ShowPublicIdentity
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'direct-desktop.ps1')

## @brief Restrict probes to canonical, non-loopback IPv4 unicast addresses.
function Test-DenbarJ1Address([string]$Address) {
    $ip = $null
    if (![Net.IPAddress]::TryParse($Address,[ref]$ip) -or $ip.AddressFamily -ne 'InterNetwork' -or $ip.ToString() -cne $Address) { return $false }
    $first = $ip.GetAddressBytes()[0]
    return $first -gt 0 -and $first -ne 127 -and $first -lt 224
}

## @brief Reject invalid operator inputs before opening files or contacting a listener.
function Assert-DenbarJ1Target([string]$Asset,[string]$Address,[string]$ExpectedBox) {
    if ($Asset -cnotmatch '\A[A-Za-z0-9._-]{1,128}\z' -or !(Test-DenbarJ1Address $Address) -or
        ($ExpectedBox -and (!(Test-DenbarJ1Address $ExpectedBox) -or $ExpectedBox -eq $Address))) { throw 'Invalid host or peer.' }
}

## @brief Parse a bounded GameStream discovery document without retaining machine names or other XML.
function ConvertFrom-DenbarJ1Discovery([string]$Text) {
    $settings = [Xml.XmlReaderSettings]::new()
    $settings.DtdProcessing = 'Prohibit'
    $settings.XmlResolver = $null
    $settings.MaxCharactersInDocument = 65536
    $inputText = [IO.StringReader]::new($Text)
    $reader = [Xml.XmlReader]::Create($inputText,$settings)
    $doc = [Xml.XmlDocument]::new()
    $doc.XmlResolver = $null
    try { $doc.Load($reader) } finally { $reader.Dispose(); $inputText.Dispose() }
    if ($doc.DocumentElement.Name -cne 'root' -or $doc.DocumentElement.GetAttribute('status_code') -cne '200') { throw 'Discovery failed.' }
    $fields = @{}
    foreach ($name in @('uniqueid','LocalIP','ExternalPort','HttpsPort','PairStatus','ServerCodecModeSupport')) {
        $nodes = $doc.SelectNodes("/root/$name")
        if ($nodes.Count -ne 1 -or $nodes[0].ChildNodes.Count -ne 1 -or $nodes[0].FirstChild.NodeType -ne 'Text') { throw 'Ambiguous discovery field.' }
        $fields[$name] = $nodes[0].InnerText
    }
    $guid = [guid]::Empty
    if (![guid]::TryParseExact($fields.uniqueid,'D',[ref]$guid) -or $guid -eq [guid]::Empty -or
        $fields.uniqueid.Length -ne 36 -or !(Test-DenbarJ1Address $fields.LocalIP) -or $fields.PairStatus -cne '0') { throw 'Invalid discovery identity.' }
    foreach ($name in @('ExternalPort','HttpsPort')) {
        if ($fields[$name] -cnotmatch '\A[1-9][0-9]{0,4}\z' -or [int]$fields[$name] -gt 65535) { throw 'Invalid media port.' }
    }
    if ($fields.ExternalPort -eq $fields.HttpsPort -or $fields.ServerCodecModeSupport -cnotmatch '\A[0-9]{1,10}\z') { throw 'Invalid media capability.' }
    return @{hostId=$fields.uniqueid;address=$fields.LocalIP;httpPort=[int]$fields.ExternalPort;httpsPort=[int]$fields.HttpsPort;codecs=[uint32]$fields.ServerCodecModeSupport}
}

## @brief Fetch only public discovery, without proxies, implicit credentials or redirects.
function Get-DenbarJ1Discovery([string]$Address,[int]$Port) {
    $req = [Net.HttpWebRequest]::Create("http://$($Address):$Port/serverinfo")
    $req.Proxy = $null
    $req.AllowAutoRedirect = $false
    $req.UseDefaultCredentials = $false
    $req.KeepAlive = $false
    $req.Timeout = $req.ReadWriteTimeout = 4000
    $reply = $req.GetResponse()
    try {
        if ([int]$reply.StatusCode -ne 200 -or $reply.ContentLength -gt 65536) { throw 'Invalid discovery response.' }
        $reader = [IO.StreamReader]::new($reply.GetResponseStream(),[Text.UTF8Encoding]::new($false,$true))
        try {
            $buffer = [char[]]::new(65537)
            $size = $reader.ReadBlock($buffer,0,$buffer.Length)
            if ($size -eq $buffer.Length) { throw 'Oversized discovery.' }
            return ConvertFrom-DenbarJ1Discovery ([string]::new($buffer,0,$size))
        } finally { $reader.Dispose() }
    } finally { $reply.Dispose() }
}

## @brief Match the served DER leaf to protected Windows configuration before sending any application bytes.
function Assert-DenbarJ1Leaf([string]$Address,[int]$Port,[string]$Digest) {
    if ($Digest -cnotmatch '\A[0-9A-F]{64}\z') { throw 'Invalid local certificate digest.' }
    $validate = Get-DenbarLeafValidator $Digest
    $client = [Net.Sockets.TcpClient]::new()
    try {
        $client.ReceiveTimeout = $client.SendTimeout = 4000
        if (!$client.ConnectAsync([Net.IPAddress]::Parse($Address),$Port).Wait(4000)) { throw 'Media TLS timed out.' }
        $tls = [Net.Security.SslStream]::new($client.GetStream(),$false,$validate)
        try {
            $tls.AuthenticateAsClient($Address,$null,[Security.Authentication.SslProtocols]::None,$false)
            $leaf = [Security.Cryptography.X509Certificates.X509Certificate2]::new($tls.RemoteCertificate)
            try {
                $now = [DateTime]::UtcNow
                if ($leaf.NotBefore.ToUniversalTime() -gt $now -or $leaf.NotAfter.ToUniversalTime() -le $now) { throw 'Media leaf outside validity interval.' }
            } finally { $leaf.Dispose() }
        } finally { $tls.Dispose() }
    } finally { $client.Dispose() }
}

## @brief Require a single registered child to own both public listeners.
function Get-DenbarJ1Process($State,$Snapshot) {
    $processes = @($Snapshot.processes)
    $expected = Join-Path $State.installRoot 'denbar-stream.exe'
    if ($Snapshot.service.state -ne 'Running' -or !$Snapshot.service.pid -or $processes.Count -ne 1 -or
        $processes[0].path -ine $expected -or !$processes[0].pid -or $processes[0].parent -ne $Snapshot.service.pid) { throw 'Unexpected media process.' }
    foreach ($port in @($State.basePort,($State.basePort - 5))) {
        $matchesForPort = @($Snapshot.listeners | Where-Object { $_.port -eq $port })
        if (!$matchesForPort.Count -or @($matchesForPort | Where-Object { $_.pid -ne $processes[0].pid }).Count) { throw 'Unverified listener ownership.' }
    }
    return $processes[0]
}

## @brief Record only a running instance with the expected protected binary and SCM process identity.
function Get-DenbarJ1Instance {
    $service = Get-CimInstance Win32_Service -Filter "Name='denbar-instance'" -ErrorAction Stop
    if (!$service -or $service.State -ne 'Running') { return $null }
    $exe = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'denbar-instance\denbar-instance.exe'
    $process = Get-CimInstance Win32_Process -Filter ("ProcessId=" + [int]$service.ProcessId) -ErrorAction Stop
    if ($process.ExecutablePath -ine $exe -or $service.PathName -ine ('"'+ $exe +'"')) { throw 'Unexpected instance service.' }
    Test-DenbarWindowsProtection $exe $false $false
    return @{version=(Get-Item -LiteralPath $exe).VersionInfo.ProductVersion;sha256=(Get-DenbarSha256 $exe)}
}

## @brief Check only the stored candidate tuple. No configuration label proves capture, encoding or Java approval.
function Get-DenbarJ1ModeHint($Collection) {
    if (!$Collection -or $Collection.schemaVersion -ne 1 -or !$Collection.activeProfileId -or
        $Collection.profiles -isnot [array]) { return 'unknown' }
    $active = @($Collection.profiles | Where-Object { $_.id -ceq $Collection.activeProfileId })
    if ($active.Count -ne 1 -or $active[0].allowedModes -isnot [array] -or
        $active[0].allowExperimental -isnot [bool] -or $active[0].requireHardware -isnot [bool]) { return 'unknown' }
    $profile = $active[0]
    if ($profile.capture -cne 'ddx' -or $profile.encoder -cne 'nvenc' -or !$profile.requireHardware) { return 'not_configured' }
    $modes = @($profile.allowedModes | Where-Object {
        $_.codec -ceq 'hevc' -and $_.width -eq 1920 -and $_.height -eq 1080 -and $_.fps -eq 60
    })
    if (!$modes.Count) { return 'not_configured' }
    if ($modes.Count -ne 1) { return 'unknown' }
    $mode = $modes[0]
    foreach ($field in @('width','height','fps','maxBitrateKbps')) {
        if ($mode.$field -isnot [int] -and $mode.$field -isnot [long]) { return 'unknown' }
    }
    if ($mode.maxBitrateKbps -lt 20000) { return 'not_configured' }
    if ($mode.maxBitrateKbps -gt 200000 -or $mode.qualification -cnotin @('Verified','Experimental')) { return 'unknown' }
    if ($mode.qualification -ceq 'Verified' -and !$mode.qualificationId) { return 'unknown' }
    if ($mode.qualification -ceq 'Experimental' -and !$profile.allowExperimental) { return 'not_configured' }
    return 'configured_only'
}

## @brief Read the active deployment, verifying its manifest, private state and public certificate under Windows ACLs.
function Get-DenbarJ1Installation {
    $base = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'DenbarStream'
    $data = Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'DenbarStream'
    $ledger = Join-Path $data 'deployment.json'
    Test-DenbarWindowsProtection $data $false $false
    Test-DenbarWindowsProtection $ledger $false $false
    if (Test-Path -LiteralPath (Join-Path $data 'transaction.json')) { throw 'Pending deployment.' }
    $state = Read-DenbarJson $ledger
    if ($state.schemaVersion -ne 2 -or $state.basePort -lt 1029 -or $state.basePort -gt 65514) { throw 'Unsupported deployment.' }
    $root = Get-DenbarManagedRoot $state $base
    Test-DenbarWindowsProtection $root $false $false
    $snapshot = Get-DenbarWindowsSnapshot $state.basePort
    Assert-DenbarOwnership $state $snapshot $base
    $child = Get-DenbarJ1Process $state $snapshot
    $manifest = Read-DenbarJson (Join-Path $root 'denbar-package.json')
    $digest = Get-DenbarHostCertificateFingerprint $state.configRoot -RequireWindowsProtection
    $settings = [IO.File]::ReadAllText((Join-Path $state.configRoot 'sunshine.conf'))
    $name = Get-DenbarImageOption $settings 'file_state'
    if (!$name) { $name = 'sunshine_state.json' }
    $file = Get-DenbarPath ([IO.Path]::Combine($state.configRoot,$name))
    if (!(Test-DenbarWithin $file $state.configRoot)) { throw 'External trust state.' }
    Test-DenbarWindowsProtection $file $true $false
    $trust = (Read-DenbarJson $file).root
    if (!$trust.uniqueid) { throw 'Missing protected media identity.' }
    $stored = if ($trust.named_devices -or $trust.devices) { 'present' } else { 'none_observed' }
    $mandatory = (Get-DenbarImageOption $settings 'lan_encryption_mode') -eq '2' -and (Get-DenbarImageOption $settings 'wan_encryption_mode') -eq '2'
    $profile = Join-Path $state.configRoot 'denbar-profiles.json'
    $profileHash = $null
    $modeHint = 'unknown'
    if (Test-Path -LiteralPath ($profile + '.journal')) { throw 'Pending profile transaction.' }
    if (Test-Path -LiteralPath $profile -PathType Leaf) {
        Test-DenbarWindowsProtection $profile $true $false
        $profileHash = Get-DenbarSha256 $profile
        $modeHint = Get-DenbarJ1ModeHint (Read-DenbarJson $profile)
    }
    return @{hostId=$trust.uniqueid;httpPort=[int]$state.basePort;httpsPort=([int]$state.basePort - 5);leaf=$digest;processId=$child.pid;
        mediaVersion=(Get-Item -LiteralPath $child.path).VersionInfo.ProductVersion;mediaHash=(Get-DenbarSha256 $child.path);
        manifestHash=$state.manifestHash;sourceCommit=$manifest.build.sourceCommit;sourceDirty=$manifest.build.sourceDirty
        encryptionRequired=$mandatory;storedTrust=$stored;instance=(Get-DenbarJ1Instance);profileHash=$profileHash;modeHint=$modeHint}
}

## @brief Emit only the approved public mapping, with observed source distinguished from an expected address.
function New-DenbarJ1Report([string]$Asset,[string]$Address,[string]$ExpectedBox,$Local,$Info,$Connections,[switch]$ShowPublicIdentity) {
    Assert-DenbarJ1Target $Asset $Address $ExpectedBox
    if ($Local.hostId -cne $Info.hostId -or $Local.httpPort -ne $Info.httpPort -or
        $Local.httpsPort -ne $Info.httpsPort -or $Address -cne $Info.address) { throw 'Discovery and local enrollment differ.' }
    $seen = $ExpectedBox -and @($Connections | Where-Object {
        $_.OwningProcess -eq $Local.processId -and $_.LocalPort -in @($Info.httpPort,$Info.httpsPort) -and
        $_.LocalAddress -ceq $Address -and $_.RemoteAddress -ceq $ExpectedBox -and $_.State -eq 'Established'
    }).Count -gt 0
    $result = [ordered]@{
        observedUtc=[DateTime]::UtcNow.ToString('o');sourceCommit=$Local.sourceCommit;sourceDirty=$Local.sourceDirty;manifestSha256=$Local.manifestHash
        mediaVersion=$Local.mediaVersion;mediaExeSha256=$Local.mediaHash;instance=$Local.instance
        httpPort=$Info.httpPort;httpsPort=$Info.httpsPort;hostIdMatched=$true;leafMatched=$true
        codecFlags=$Info.codecs;hevcAdvertised=[bool]($Info.codecs -band 256);encryptionRequiredInConfig=$Local.encryptionRequired
        storedTrust=$Local.storedTrust;boxSourceObserved=[bool]$seen;hevc1080p60At20000=$Local.modeHint;profileVerified=$false;dispatch='not_evaluated'
    }
    if ($ShowPublicIdentity) {
        $result.assetId=$Asset
        $result.hostId=$Info.hostId
        $result.privateIp=$Address
        $result.mediaSha256=$Local.leaf
        if ($seen) { $result.boxSource=$ExpectedBox }
    }
    return [pscustomobject]$result
}

## @brief Observe one local interface without a deployment lock, checking for concurrent changes before returning.
function Get-DenbarJ1Evidence([string]$Asset,[string]$Address,[string]$ExpectedBox,[switch]$ShowPublicIdentity) {
    Assert-DenbarJ1Target $Asset $Address $ExpectedBox
    if (!(Get-NetIPAddress -AddressFamily IPv4 -IPAddress $Address -ErrorAction Stop)) { throw 'Local interface required.' }
    $local = Get-DenbarJ1Installation
    $info = Get-DenbarJ1Discovery $Address $local.httpPort
    Assert-DenbarJ1Leaf $Address $local.httpsPort $local.leaf
    $connections = @()
    if ($ExpectedBox) {
        $connections = @(Get-NetTCPConnection -ErrorAction Stop | Where-Object { $_.OwningProcess -eq $local.processId -and $_.RemoteAddress -ceq $ExpectedBox })
    }
    $after = Get-DenbarJ1Installation
    foreach ($field in @('processId','manifestHash','mediaHash','hostId','leaf','httpPort','httpsPort','storedTrust','encryptionRequired','modeHint','profileHash')) {
        if ($after[$field] -cne $local[$field]) { throw 'Unstable deployment.' }
    }
    return New-DenbarJ1Report $Asset $Address $ExpectedBox $local $info $connections -ShowPublicIdentity:$ShowPublicIdentity
}

if ($MyInvocation.InvocationName -eq '.') { return }
try {
    Get-DenbarJ1Evidence $AssetId $MediaIPv4 $BoxIPv4 -ShowPublicIdentity:$ShowPublicIdentity | ConvertTo-Json -Depth 4
} catch {
    # Neither a registry error nor an XML exception may reveal paths or account material.
    [Console]::Error.WriteLine('J1 identity unverified. Check local ownership, ACLs, interface, listeners, ledger, protected state and TLS leaf.')
    exit 1
}
