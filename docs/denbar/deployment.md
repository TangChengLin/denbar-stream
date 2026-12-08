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

The SCM name and display name are `denbar-stream`. Its ImagePath points to
`tools/sunshinesvc.exe`. The wrapper starts `denbar-stream.exe` in the active
console session. The managed installer can identify a previous Denbar
`SunshineService` from its protected deployment record. Drain the host before
migration. A separate Sunshine installation or an unknown service owner
requires operator reconciliation. See [managed installation and rollback](windows-service.md).

With base port 47989, check TCP 47984/47989/47990/48010 and UDP
47998/47999/48000. Alternative ports use the corresponding offsets. Firewall
rules allow media and control ports for the installed executable. TCP 47990
serves the local management adapter on loopback. Verify that the edge ACL
authorizes only the assigned client before connecting a host to the public network.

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

The wrapper starts the media process in the active console session. After setup
completes, validate the service, its desktop child and all four TCP listeners.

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

## Windows instance integration

The pilot image uses the Denbar integration branch. The package inventory records
the source revision, working-tree state, dependency-lock hash, upstream parent,
license and file hashes. Record the ZIP's SHA-256 alongside the deployed Windows,
GPU and virtual-device driver versions.

The instance adapter calls the local HTTPS service on the base port plus one
(default 47990). Pin the host's DER certificate SHA-256 before sending its
Basic credentials. A fresh install generates a random credential on that host
and grants the instance service SID read access to `denbar-management.json`.
Preserve each host's credentials, key and client trust list across upgrades.
See the [credential handoff and certificate rotation procedure](windows-service.md).

| Stage | Adapter contract |
| --- | --- |
| Prepare | Snapshot `GET /api/clients/list` (`named_certs`). Accept a pairing window only for the current exclusive lease. Use authenticated `GET /api/csrf-token` to obtain `csrf_token` and send it as `X-CSRF-Token` on mutations. |
| Pair | Read `GET /api/pin` (`pairings[].id`, `address`, `name`). Match exactly one pending request during the lease window. Submit its ID as `pairing_id`, the four-digit PIN and a unique session name to `POST /api/pin`. Check JSON `status` and bind the one newly trusted UUID. Cancel an outstanding request with `DELETE /api/pin`. |
| Launch | Read Moonlight's application list. The shipped “云游戏” entry has ID `1811640719`. The image requires a registered app ID. Its command invokes the instance package's `denbar-launcher.exe` under the game account. The launcher accepts the permit and starts the registered game. |
| Observe and reconnect | Correlate `CLIENT CONNECTED` and `CLIENT DISCONNECTED` with media process creation time and the lease. A gap in the log requires reconciliation. Keep the game alive through reconnect. Use the launcher's game-window event and the box's presented first frame as separate measurements. |
| Revoke | Remove the bound UUID with `POST /api/clients/unpair` and check `status`. Verify the trust list, stream termination, rejected reconnect and edge ACL expiry separately. Reserve `POST /api/apps/close` for cleanup after the instance service confirms game data is safe. |

The “云游戏” app sets `allow-client-quit=false`. A box that sends `/cancel`
disconnects and leaves the launcher and game running. Revoking all clients
also stops their streams while preserving this app. The running app keeps the
policy selected at launch. After the game reaches a safe save point, the
instance service can explicitly close the app through the local management API.

The image requests DDX and hardware NVENC. The instance desktop helper selects
and reads back the display mode. Bind the verified capture adapter, output and
audio endpoint on each host. New 2560×1440 at 300 Hz and 3840×2160 at 60 Hz
modes carry experimental status until hardware qualification. Measure distinct
captured, encoded and presented frames, test stereo and held-input release,
then disconnect the control plane and restart only the instance service. Record
the media PID and game PID before and after. The independent lease cutoff and
per-session IP rules must be active at the edge before accepting users.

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
