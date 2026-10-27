# Windows deployment and rollback

The development checkout uses an isolated foreground instance. No installed
service has been replaced. Use a Release build without test coverage for later
performance qualification. A successful build or installer exit code is not
evidence that capture, audio, input or the selected media mode works.

## Package and preflight

Keep a versioned ZIP with its full source revision, recursive dependency lock,
binary/package SHA-256 and this document. Use the existing CMake install rules;
they include the service wrapper, shaders, web assets, audio/display tools and
upstream setup scripts. Run CPack from UCRT64 with the repository's documented
MSYS2 prefix. Do not execute setup scripts while checking ZIP contents.

Before any installer or old-version uninstaller runs:

```powershell
powershell.exe -NoProfile -File tools/denbar/verify-install.ps1 `
  -InstallRoot C:\Staging\Denbar -Mode Preflight `
  -PackageRevision <full-40-character-source-commit> `
  -ConfigBackupPath C:\PrivateBackup\Denbar
```

The script is read-only. It emits JSON and returns nonzero for conflicts or
incomplete evidence. Required fields are `packageRevision`, `serviceStatus`,
`portConflict`, `inputDriverStatus`, `configBackupPath` and `errors`. Unknown
process ownership or failed inventory is a failure, including IPv6 listeners.
The reported executable hash is observed evidence; compare it with the release
manifest delivered with the package. A user-supplied revision alone is not
cryptographic proof of binary provenance.

The existing service names are `SunshineService` and legacy `sunshinesvc`.
An existing service always conflicts with a fresh-install preflight. Preserve
the existing service and stop here until the operator chooses an upgrade or
removal. The upstream service installer stops and reconfigures the same name;
NSIS can uninstall an existing installation before setup. Running either before
preflight defeats this protection. Denbar does not claim the upstream installer
itself prevents overwrite.

With base port 47989, check TCP 47984/47989/47990/48010 and UDP
47998/47999/48000. Alternative ports use the corresponding offsets. Firewall
rules are program-specific TCP/UDP rules named `Sunshine`; check their executable
path, direction, scope and enabled state. Do not remove every rule with that
name when another installation might own one.

## Credentials and configuration

Before an approved upgrade, back up the entire selected configuration directory,
including `sunshine.conf`, pairing state, credentials, certificate/private key,
`denbar-profiles.json` and any `.journal`, `.status` and lock-file metadata.
Inspect custom `pkey`, `cert`, `file_state` and `credentials_file` paths in the
configuration and include those files even when outside that directory.
Do not copy private credentials into the release ZIP, Git, client report or
shared capability file. Restrict the backup to its operator, SYSTEM and trusted
administrators; the verifier rejects broad Users/Authenticated Users/Everyone
access. Compare protected file hashes before and after upgrade or rollback.

Stop the old instance only when replacement has been approved. Keep its complete
versioned binary/assets directory and the backup. Never mix shaders, DLLs or web
assets from different versions. Restore a complete old package when rolling back.

The existing wrapper starts Sunshine in the active interactive Windows session.
Reuse it; a direct Session 0 capture process is not an equivalent deployment.
The existing installer can report success despite setup failures, so validate
the running service and all four TCP listeners separately:

```powershell
powershell.exe -NoProfile -File tools/denbar/verify-install.ps1 `
  -InstallRoot C:\ProgramFiles\Denbar -Mode Installed `
  -PackageRevision <full-40-character-source-commit>
```

Then verify authenticated management, the actual hardware encoder and a paired
client. Neither service existence nor open ports certify media or input.
Virtual HID broker/device and ViGEm are separate observations. This package does
not silently install input drivers, certificates or trust roots. Minimum broker
version in the pinned upstream code is `2026.914.1218.10`; validate its actual
version and permissions before relying on it. ViGEm is only a limited gamepad
fallback and does not prove keyboard/mouse input.

## Recovery and uninstall

Profile changes use the startup journal described in [profiles.md](profiles.md).
A failed candidate is restored before a clean restart; unknown external edits
are preserved and block admission. Do not delete a journal to force acceptance.
Back up the blocked files first and use the recorded error to resolve ownership
or restore the known matching configuration set.

If an approved binary upgrade fails, stop only the verified new instance, restore
the previous package and protected configuration together, then verify service
ownership, ports, management, pairing and one real stream again. Preserve failure
logs with secrets removed. Uninstall must retain user configuration and backups;
do not accept the upstream option to recursively remove them unless the operator
explicitly requests data deletion.

Fresh install, repeat install, installer failure rollback, upgrade with pairing
retention and uninstall retention remain real deployment gates. A staging ZIP
check and deterministic conflict tests do not mark these machine-changing gates
as passed. This development task does not authorize replacing an existing service.
