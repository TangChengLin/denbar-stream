<# .SYNOPSIS Provision a host-local HTTPS administrator before the media service starts. #>

## @brief Compute the protected TLS leaf's SHA-256 pin and optionally export that same public leaf.
# @param ConfigRoot Active media configuration directory obtained through trusted local deployment metadata.
# @param PublicCertificatePath Optional new local PEM file for out-of-band client provisioning.
# @param RequireWindowsProtection Verify the installed configuration, settings file and selected certificate against the Windows deployment ACL policy before use.
# @return Uppercase hexadecimal SHA-256 over DER bytes, suitable for pinning the leaf certificate.
function Get-DenbarHostCertificateFingerprint([string]$ConfigRoot,[string]$PublicCertificatePath,[switch]$RequireWindowsProtection) {
    $root = Get-DenbarPath $ConfigRoot
    $settingsPath = Get-DenbarPath (Join-Path $root 'sunshine.conf')
    if ($RequireWindowsProtection) {
        Test-DenbarWindowsProtection $root $true $false
        Test-DenbarWindowsProtection $settingsPath $true $false
    }
    $settings = [IO.File]::ReadAllText($settingsPath)
    $name = Get-DenbarImageOption $settings 'cert'
    if (-not $name) { $name = 'credentials/cacert.pem' }
    $path = Get-DenbarPath ([IO.Path]::Combine($root,$name))
    if (-not (Test-DenbarWithin $path $root)) { throw 'TLS certificate must be inside the protected configuration.' }
    if ($RequireWindowsProtection) { Test-DenbarWindowsProtection $path $true $false }
    $pem = [IO.File]::ReadAllText($path)
    $match = [regex]::Match($pem,'\A\s*-----BEGIN CERTIFICATE-----\s+(?<der>[a-zA-Z0-9+/=\s]+?)\s+-----END CERTIFICATE-----\s*\z')
    if (-not $match.Success) { throw 'Expected a single public PEM certificate.' }
    $der = [Convert]::FromBase64String($match.Groups['der'].Value)
    $cert = [Security.Cryptography.X509Certificates.X509Certificate2]::new($der)
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        if ($PublicCertificatePath) {
            $destination = Get-DenbarPath ($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($PublicCertificatePath))
            $base64 = [Convert]::ToBase64String($cert.RawData,[Base64FormattingOptions]::InsertLineBreaks)
            $bytes = [Text.Encoding]::ASCII.GetBytes("-----BEGIN CERTIFICATE-----`r`n$base64`r`n-----END CERTIFICATE-----`r`n")
            $output = [IO.File]::Open($destination,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
            try { $output.Write($bytes,0,$bytes.Length) } finally { $output.Dispose() }
        }
        return [BitConverter]::ToString($sha.ComputeHash($cert.RawData)).Replace('-','')
    }
    finally { $sha.Dispose(); $cert.Dispose() }
}

## @brief Match http::save_user_creds, including util::hex's default reversed byte order.
function Get-DenbarManagementDigest([string]$Password,[string]$Salt) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        $digest = $sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($Password + $Salt))
        [Array]::Reverse($digest)
        return [BitConverter]::ToString($digest).Replace('-','')
    } finally { $sha.Dispose() }
}

## @brief Publish complete credential data by atomic rename inside a private configuration directory.
function Write-DenbarCredentialDocument([string]$Path,[string]$Text,[bool]$Replace) {
    $temp = $Path + '.' + [guid]::NewGuid().ToString('N') + '.tmp'
    try {
        [IO.File]::WriteAllText($temp,$Text,[Text.UTF8Encoding]::new($false))
        if ($Replace) { [IO.File]::Replace($temp,$Path,[NullString]::Value) }
        else { [IO.File]::Move($temp,$Path) }
    } finally { if ([IO.File]::Exists($temp)) { [IO.File]::Delete($temp) } }
}

## @brief Initialize missing native credentials, preserving existing pairings and pre-provisioned administrators.
# @param ConfigRoot Directory restricted to the service and local administrators before this call.
# @param CheckOnly Validate the active verifier without generating secrets or changing files.
# @return In check mode, true if the native administrator is ready.
function Initialize-DenbarManagementCredentials([string]$ConfigRoot,[switch]$CheckOnly) {
    $root = Get-DenbarPath $ConfigRoot
    $utf8 = [Text.UTF8Encoding]::new($false,$true)
    $config = Join-Path $root 'sunshine.conf'
    $settings = if ([IO.File]::Exists($config)) { [IO.File]::ReadAllText($config,$utf8) } else { '' }
    $name = Get-DenbarImageOption $settings 'credentials_file'
    if (-not $name) { $name = Get-DenbarImageOption $settings 'file_state' }
    if (-not $name) { $name = 'sunshine_state.json' }
    $path = Get-DenbarPath ([IO.Path]::Combine($root,$name))
    $handoff = Get-DenbarPath (Join-Path $root 'denbar-management.json')
    if (-not (Test-DenbarWithin $path $root) -or $path -ieq $handoff -or
        $path -in @($config,(Join-Path $root 'apps.json'),(Join-Path $root 'denbar-profiles.json'))) {
        throw 'Invalid management credential path in the streaming image.'
    }
    $defaults = @{log_path='sunshine.log';cert='credentials/cacert.pem';pkey='credentials/cakey.pem';file_state='sunshine_state.json'}
    foreach ($key in $defaults.Keys) {
        $value = Get-DenbarImageOption $settings $key
        if (-not $value) { $value = $defaults[$key] }
        $other = [IO.Path]::GetFullPath([IO.Path]::Combine($root,$value))
        if ($other -ieq $handoff -or ($other -ieq $path -and $key -ne 'file_state')) {
            throw 'Credential and service data paths must be separate.'
        }
    }
    $exists = [IO.File]::Exists($path)
    $original = if ($exists) { [IO.File]::ReadAllText($path,$utf8) } else { '{}' }
    try {
        if (-not $original.TrimStart().StartsWith('{')) { throw 'invalid' }
        $record = $original | ConvertFrom-Json -ErrorAction Stop
        $secret = Read-DenbarJson $handoff
    } catch { throw 'Cannot read the existing management credential data.' }
    $fields = @($record.PSObject.Properties.Name)
    if ($secret -and ($secret.username -isnot [string] -or !$secret.username -or $secret.password -isnot [string] -or !$secret.password)) {
        throw 'The protected management handoff is incomplete.'
    }
    if (@($fields | Where-Object { $_ -in @('username','salt','password') }).Count) {
        if ($fields -cnotcontains 'username' -or $fields -cnotcontains 'salt' -or $fields -cnotcontains 'password' -or
            $record.username -isnot [string] -or !$record.username -or $record.username.Contains(':') -or
            $record.salt -isnot [string] -or !$record.salt -or $record.password -cnotmatch '^[0-9A-F]{64}$') { throw 'Existing native management credentials are incomplete.' }
        if ($secret -and ($secret.username -cne $record.username -or (Get-DenbarManagementDigest $secret.password $record.salt) -cne $record.password)) {
            throw 'The protected management handoff differs from the existing administrator.'
        }
        if ($CheckOnly) { return $true }
        return
    }
    if ($CheckOnly) { return $false }
    $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
    try {
        if (-not $secret) {
            $bytes = [byte[]]::new(32)
            $rng.GetBytes($bytes)
            $secret = @{username='denbar-instance';password=[Convert]::ToBase64String($bytes)}
            # Commit the recoverable handoff first. A retry reuses this same secret.
            Write-DenbarCredentialDocument $handoff ($secret | ConvertTo-Json -Compress) $false
        }
        $bytes = [byte[]]::new(16)
        $rng.GetBytes($bytes)
        $salt = [Convert]::ToBase64String($bytes)
    } finally { $rng.Dispose() }
    $credentials = @{username=$secret.username;salt=$salt;password=(Get-DenbarManagementDigest $secret.password $salt)} | ConvertTo-Json -Compress
    # Insert top-level fields so unknown, deeply nested pairing state keeps its original bytes.
    $fieldsText = $credentials.Substring(1,$credentials.Length-2)
    $tail = $original.Substring($original.IndexOf('{')+1)
    if (-not $tail.TrimStart().StartsWith('}')) { $fieldsText += ',' }
    Write-DenbarCredentialDocument $path ('{'+$fieldsText+$tail) $exists
}
