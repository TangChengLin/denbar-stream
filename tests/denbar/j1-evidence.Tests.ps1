<# .SYNOPSIS Exercise J1 discovery, pinning, process ownership and default redaction without a deployment. #>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../tools/denbar/j1-evidence.ps1')

## @brief Fail without printing any real or simulated host material.
function Assert-J1([bool]$Condition,[string]$Reason) {
    if (!$Condition) { throw $Reason }
    ++$script:checks
}

## @brief Verify that a rejected case cannot produce a registration object.
function Assert-J1Refuses([scriptblock]$Check,[string]$Reason) {
    $failed = $false
    try { & $Check | Out-Null } catch { $failed = $true }
    Assert-J1 $failed $Reason
}

$script:checks = 0
$probePath = Join-Path $PSScriptRoot '../../docs/denbar/j1-desktop-profile.example.json'
$probe = Read-DenbarJson $probePath
$candidate = @{schemaVersion=1;activeProfileId=$probe.id;profiles=@($probe)}
Assert-J1 ($probe.allowedModes.Count -eq 1 -and $probe.allowedModes[0].qualification -ceq 'Experimental' -and
    !$probe.allowedModes[0].qualificationId) 'The discovery probe must never claim measured qualification.'
Assert-J1 ((Get-DenbarJ1ModeHint $candidate) -ceq 'configured_only') 'The explicit laboratory profile should admit the test budget.'
$defaults = Get-DenbarImageProfileText '' '' | ConvertFrom-Json
Assert-J1 ((Get-DenbarJ1ModeHint $defaults) -ceq 'not_configured') 'High resolution modes do not imply 1080p60 support.'
$retained = Get-DenbarImageProfileText ($candidate | ConvertTo-Json -Depth 12) '' | ConvertFrom-Json
Assert-J1 ((Get-DenbarJ1ModeHint $retained) -ceq 'configured_only') 'A staged hardware image must preserve an explicitly supplied test mode.'
foreach ($key in @('width','height','fps','codec','maxBitrateKbps','qualification')) {
    $mode = $probe.allowedModes[0]
    $old = $mode.$key
    $mode.$key = if ($key -eq 'maxBitrateKbps') { 19999 } elseif ($key -eq 'qualification') { 'Verified' } else { 'invalid' }
    Assert-J1 ((Get-DenbarJ1ModeHint $candidate) -cne 'configured_only') 'Reject malformed profiles, insufficient budget and unsubstantiated qualification.'
    $mode.$key = $old
}
$probe.allowExperimental = $false
Assert-J1 ((Get-DenbarJ1ModeHint $candidate) -ceq 'not_configured') 'Disabled experiments cannot admit this probe.'
$probe.allowExperimental = 'true'
Assert-J1 ((Get-DenbarJ1ModeHint $candidate) -ceq 'unknown') 'String booleans are ambiguous.'
$probe.allowExperimental = $true
$probe.encoder = 'quicksync'
Assert-J1 ((Get-DenbarJ1ModeHint $candidate) -ceq 'not_configured') 'Other GPU profiles cannot validate this host.'
$probe.encoder = 'nvenc'
$probe.allowedModes[0].maxBitrateKbps = '20000'
Assert-J1 ((Get-DenbarJ1ModeHint $candidate) -ceq 'unknown') 'Do not coerce numeric strings.'
$probe.allowedModes[0].maxBitrateKbps = 200001
Assert-J1 ((Get-DenbarJ1ModeHint $candidate) -ceq 'unknown') 'Respect the native upper bound.'
$probe.allowedModes[0].maxBitrateKbps = 20000
$probe.allowedModes[0].qualification = 'Verified'
$probe.allowedModes[0].qualificationId = 'opaque-reference'
Assert-J1 ((Get-DenbarJ1ModeHint $candidate) -ceq 'configured_only') 'A qualification label alone never verifies this session.'
$probe.allowedModes += $probe.allowedModes[0]
Assert-J1 ((Get-DenbarJ1ModeHint $candidate) -ceq 'unknown') 'Duplicate tuples must fail closed.'
Assert-J1 ((Get-DenbarJ1ModeHint $null) -ceq 'unknown') 'A missing profile must remain unknown.'
$candidate.profiles += $probe
Assert-J1 ((Get-DenbarJ1ModeHint $candidate) -ceq 'unknown') 'Duplicate active profiles must fail closed.'
$identity = 'aabbccdd-1010-2020-3030-010203040506'
$sample = '<root status_code="200"><uniqueid>'+ $identity +'</uniqueid><LocalIP>192.0.2.1</LocalIP>' +
    '<ExternalPort>48989</ExternalPort><HttpsPort>48984</HttpsPort><PairStatus>0</PairStatus>' +
    '<ServerCodecModeSupport>786689</ServerCodecModeSupport><hostname>private-host</hostname></root>'
$info = ConvertFrom-DenbarJ1Discovery $sample
Assert-J1 ($info.hostId -ceq $identity -and $info.httpsPort -eq 48984 -and $info.httpPort -eq 48989) 'Incorrect discovery endpoints.'
foreach ($bad in @($sample.Replace('200','401'),$sample.Replace('</root>','<uniqueid>duplicate</uniqueid></root>'),
                   $sample.Replace('48984','65536'),$sample.Replace('48984','48989'),$sample.Replace('48984','48984.0'),
                   $sample.Replace('786689','-1'),$sample.Replace('192.0.2.1','127.1'),$sample.Replace('192.0.2.1','224.0.0.1'),
                   $sample.Replace($identity,'invalid'),$sample.Replace($identity,[guid]::Empty.ToString()),
                   $sample.Replace('>0</PairStatus>','>1</PairStatus>'),('<!DOCTYPE root>'+ $sample),($sample + (' ' * 65536)))) {
    Assert-J1Refuses { ConvertFrom-DenbarJ1Discovery $bad } 'Unsafe or ambiguous discovery was accepted.'
}

# Use a local synthetic leaf and ephemeral ports. Both TCP exchanges are unprivileged and read-only.
$rsa = [Security.Cryptography.RSA]::Create(2048)
$template = [Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=fixture',$rsa,[Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.RSASignaturePadding]::Pkcs1)
$generated = $template.CreateSelfSigned([DateTimeOffset]::UtcNow.AddMinutes(-1),[DateTimeOffset]::UtcNow.AddHours(1))
$cert = [Security.Cryptography.X509Certificates.X509Certificate2]::new($generated.Export('Pfx'))
$generated.Dispose()
$sha = [Security.Cryptography.SHA256]::Create()
try { $digest = [BitConverter]::ToString($sha.ComputeHash($cert.RawData)).Replace('-','') } finally { $sha.Dispose() }
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0)
$listener.Start()
$server = [powershell]::Create()
try {
    $port = $listener.LocalEndpoint.Port
    $serve = {
        param($Listener,$Certificate,$Xml)
        $ErrorActionPreference = 'Stop'
        foreach ($step in 0..2) {
            $peer = $Listener.AcceptTcpClient()
            try {
                $peer.ReceiveTimeout = 5000
                if ($step -eq 0) {
                    $stream = $peer.GetStream()
                    $reader = [IO.StreamReader]::new($stream)
                    if ($reader.ReadLine() -cne 'GET /serverinfo HTTP/1.1') { throw 'Unexpected discovery request.' }
                    while ($line = $reader.ReadLine()) {
                        if ($line -match 'Authorization|Cookie|CSRF') { throw 'Public discovery must not send credentials.' }
                    }
                    $response = "HTTP/1.1 200 OK`r`nContent-Length: $($Xml.Length)`r`nConnection: close`r`n`r`n$Xml"
                    $wire = [Text.Encoding]::ASCII.GetBytes($response)
                    $stream.Write($wire,0,$wire.Length)
                } else {
                    $tls = [Net.Security.SslStream]::new($peer.GetStream())
                    try {
                        $tls.AuthenticateAsServer($Certificate,$false,[Security.Authentication.SslProtocols]::Tls12,$false)
                        if ($tls.ReadByte() -ge 0) { throw 'TLS probe sent application data.' }
                    } catch [Security.Authentication.AuthenticationException] {
                        if ($step -ne 2) { throw }
                    } catch [IO.IOException] {
                        if ($step -ne 2) { throw }
                    } finally { $tls.Dispose() }
                }
            } finally { $peer.Dispose() }
        }
    }
    $server.AddScript($serve.ToString()).AddArgument($listener).AddArgument($cert).AddArgument($sample) | Out-Null
    $result = $server.BeginInvoke()
    $read = Get-DenbarJ1Discovery '127.0.0.1' $port
    Assert-J1 ($read.hostId -ceq $identity) 'HTTP discovery did not use the requested test listener.'
    Assert-DenbarJ1Leaf '127.0.0.1' $port $digest
    Assert-J1Refuses { Assert-DenbarJ1Leaf '127.0.0.1' $port ('0' * 64) } 'A rotated leaf must not be trusted automatically.'
    Assert-J1 ($result.AsyncWaitHandle.WaitOne(5000)) 'Loopback probe did not finish.'
    $server.EndInvoke($result)
    Assert-J1 (!$server.HadErrors) 'Unexpected loopback traffic.'
} finally {
    $listener.Stop()
    $server.Dispose()
    $cert.Dispose()
    $rsa.Dispose()
}

$paths = @{installRoot='fixture';wrapper='fixture-wrapper';basePort=48989}
$child = @{path='fixture\denbar-stream.exe';parent=10;pid=11;session=1}
$listenerA = @{port=48989;pid=11}
$listenerB = @{port=48984;pid=11}
$snapshot = @{service=@{pid=10;state='Running'};processes=@($child);listeners=@($listenerA,$listenerB)}
Assert-J1 ((Get-DenbarJ1Process $paths $snapshot).pid -eq 11) 'The selected child must own both listeners.'
$listenerB.pid = 12
Assert-J1Refuses { Get-DenbarJ1Process $paths $snapshot } 'Foreign HTTPS listener was accepted.'
$listenerB.pid = 11
$child.parent = 90
Assert-J1Refuses { Get-DenbarJ1Process $paths $snapshot } 'Unrelated media process was accepted.'
$child.parent = 10
$snapshot.service.state = 'Stopped'
Assert-J1Refuses { Get-DenbarJ1Process $paths $snapshot } 'Stopped SCM service was accepted.'

$installation = @{hostId=$identity;httpPort=48989;httpsPort=48984;leaf=$digest;processId=11;mediaVersion='0.0.0-test';mediaHash=('A' * 64);
                  profileHash=('D' * 64);modeHint='configured_only';
                  manifestHash=('B' * 64);sourceCommit=('a' * 40);encryptionRequired=$true;storedTrust='present';instance=$null}
$incoming = [pscustomobject]@{OwningProcess=11;LocalPort=48984;LocalAddress='192.0.2.1';RemoteAddress='192.0.2.2';State='Established'}
$arguments = @{Asset='synthetic-01';Address='192.0.2.1';ExpectedBox='192.0.2.2';Local=$installation;Info=$info;Connections=@($incoming)}
$redacted = New-DenbarJ1Report @arguments
$text = $redacted | ConvertTo-Json -Depth 6
foreach ($secret in @($digest,$identity,'private-host','192.0.2.','synthetic-01','fixture-wrapper')) {
    Assert-J1 (!$text.Contains($secret)) 'Default report leaked identifying material.'
}
Assert-J1 ($redacted.boxSourceObserved -and $redacted.hevcAdvertised -and !$redacted.profileVerified -and $redacted.storedTrust -eq 'present') 'Coverage of redacted evidence is incomplete.'
Assert-J1 ($redacted.hevc1080p60At20000 -ceq 'configured_only' -and !$redacted.profileVerified) 'Never substitute a configured tuple for hardware acceptance.'
$shown = New-DenbarJ1Report @arguments -ShowPublicIdentity
Assert-J1 ($shown.hostId -ceq $identity -and $shown.assetId -ceq 'synthetic-01' -and $shown.mediaSha256 -ceq $digest -and $shown.boxSource -ceq '192.0.2.2') 'Explicit public mapping missing.'
foreach ($key in @('OwningProcess','LocalPort','RemoteAddress','LocalAddress','State')) {
    $old = $incoming.$key
    $incoming.$key = '99'
    $unknown = New-DenbarJ1Report @arguments -ShowPublicIdentity
    Assert-J1 (!$unknown.boxSourceObserved -and !$unknown.boxSource) 'Expected box address must never substitute for a live connection.'
    $incoming.$key = $old
}
foreach ($key in @('hostId','httpPort','httpsPort')) {
    $old = $installation.$key
    $installation.$key = '1'
    Assert-J1Refuses { New-DenbarJ1Report @arguments } 'Mismatched public and protected records were accepted.'
    $installation.$key = $old
}
$arguments.ExpectedBox = '192.0.2.1'
Assert-J1Refuses { New-DenbarJ1Report @arguments } 'The server cannot be its own client.'
$arguments.ExpectedBox = ''
$arguments.Address = '192.0.2.4'
Assert-J1Refuses { New-DenbarJ1Report @arguments } 'Mismatched LocalIP was accepted.'

# Exercise the complete read-only sequence with a changing Windows snapshot and no real administrator APIs.
function Get-NetIPAddress { param([string]$AddressFamily,[string]$IPAddress) return $IPAddress -ceq '192.0.2.1' }
function Get-DenbarJ1Installation {
    ++$script:reads
    $snapshotCopy = $installation.Clone()
    if ($script:reads -eq 2 -and $script:changed) { $snapshotCopy[$script:changed] = 'changed' }
    return $snapshotCopy
}
function Get-DenbarJ1Discovery([string]$Address,[int]$Port) {
    Assert-J1 ($Address -ceq '192.0.2.1' -and $Port -eq 48989) 'Unexpected HTTP probe.'
    return $info
}
function Assert-DenbarJ1Leaf([string]$Address,[int]$Port,[string]$Digest) {
    Assert-J1 ($Address -ceq '192.0.2.1' -and $Port -eq 48984 -and $Digest -ceq $installation.leaf) 'Unexpected TLS probe.'
}
function Get-NetTCPConnection { return $incoming }
$script:reads = 0
Assert-J1Refuses { Get-DenbarJ1Evidence 'fixture' '192.0.2.4' '' } 'Only a local media address may be queried.'
Assert-J1Refuses { Get-DenbarJ1Evidence 'fixture' '127.0.0.1' '' } 'Loopback cannot represent a J1 LAN host.'
Assert-J1Refuses { Get-DenbarJ1Evidence '' '192.0.2.1' '' } 'Do not guess the asset.'
Assert-J1Refuses { Get-DenbarJ1Evidence 'fixture' '192.0.2.1' '192.0.2.1' } 'Refuse the wrong peer before probing.'
Assert-J1 ($script:reads -eq 0) 'Bad input must not cause network traffic or inventory access.'
foreach ($script:changed in @('leaf','processId','mediaHash','hostId','httpPort','httpsPort','manifestHash','storedTrust','encryptionRequired','modeHint','profileHash')) {
    $script:reads = 0
    Assert-J1Refuses { Get-DenbarJ1Evidence 'fixture' '192.0.2.1' '192.0.2.2' } 'Changed inventory must not yield a verified identity.'
}
$script:changed = ''
$script:reads = 0
$report = Get-DenbarJ1Evidence 'fixture' '192.0.2.1' '192.0.2.2' -ShowPublicIdentity
Assert-J1 ($script:reads -eq 2 -and $report.hostId -ceq $identity -and $report.boxSource -ceq '192.0.2.2') 'Live correlation failed.'
$report = Get-DenbarJ1Evidence 'fixture' '192.0.2.1' ''
Assert-J1 (!$report.boxSourceObserved -and !$report.hostId -and $report.dispatch -eq 'not_evaluated') 'Default output should be restricted.'
Write-Output "J1 evidence checks passed ($checks)."
