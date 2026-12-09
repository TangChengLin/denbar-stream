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

Before first installation, sign the ordinary game user into the local Windows
console and confirm that its desktop and display work. Elevate the installer
from that session. The wrapper reports Running to SCM before waiting for an
active console and starts the media process there when a session token is
available. On a later cold boot it retries every three seconds until then.
The installer fails its start check immediately if Windows reports no console.
If a console exists, it waits up to 60 seconds for its child and four TCP
listeners. After a failed installation, establish the console desktop and retry.
Recover any interrupted transaction first.

```powershell
powershell.exe -NoProfile -File tools/denbar/verify-install.ps1 `
  -InstallRoot C:\ProgramFiles\Denbar -Mode Installed `
  -PackageRevision <full-40-character-source-commit>
```

Then verify authenticated management, the actual hardware encoder and a paired
client displaying the signed-in user's desktop and accepting input. Windows
can expose a console session at the login screen. A separate RDP session can
also show a desktop that the active console is not displaying.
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
| Prepare | Check `GET /api/clients/list` (`named_certs`) for trust left by a previous lease. Authorize one entry for the current exclusive lease. Use authenticated `GET /api/csrf-token` to obtain `csrf_token` and send it as `X-CSRF-Token` on mutations. |
| Pair | Open the one-use window below with the lease's `entryType` before the box starts its handshake. Bind the UUID and role reported by the host to that lease. |
| Launch | Read the authenticated Moonlight `/applist`. A game lease exposes only “云游戏” (`1811640719`), which calls the instance package's `denbar-launcher.exe` as the game user. A desktop lease exposes only “云桌面” (`7608024`), which streams the existing Windows desktop without running a launcher, game, or preparation command. |
| Observe and reconnect | Correlate `CLIENT CONNECTED` and `CLIENT DISCONNECTED` with media process creation time and the lease. Reconcile any gap. Reuse the lease certificate to resume its own running entry. Measure the first presented frame on the box for either role and the launcher's game-window event for a game lease. |
| Revoke | Withdraw the lease's edge ACL and remove its bound UUID with `POST /api/clients/unpair`. Check the response, trust list, stream termination and rejected reconnect. Close the retained entry through `POST /api/apps/close`, after confirming game data is safe for a game lease. |

Both entries set `allow-client-quit=false`. A box that sends `/cancel`
disconnects and leaves its entry active for same-lease reconnect. Closing the
desktop entry ends its media session and leaves the Windows user signed in.
To change roles, end the old lease, revoke its client and close its running
entry before opening the next window.

### Unattended Moonlight pairing

The initial rollout supports cloud desktop on hosts that have only the media
service installed. Send `entryType: "desktop"` explicitly. A new game
lease requires the configured `denbar-launcher.exe`. When it is missing,
opening the game window returns HTTP 503 with `game_launcher_unavailable`.
After installing the launcher at the registered location, request a new game
lease. The media service checks the launcher again.

The instance controller can arm a one-use window before telling the assigned
box to connect. The box must use the same four-digit PIN that it sent to the
authenticated control plane for this lease. A client that only displays the
PIN on its screen needs a box-side integration for unattended first pairing.

All calls below use the pinned management HTTPS connection on loopback and
the machine's Basic credentials. Fetch `csrf_token` from `GET /api/csrf-token`.
Include it in the `X-CSRF-Token` header on POST and DELETE and send JSON as
`application/json`. Keep the PIN in memory and preserve leading zeroes.

| Request | Controller behavior |
| --- | --- |
| `POST /api/denbar/pairing-window` | Send `sessionId`, `address`, `pin`, `ttlSeconds` and `entryType`. Supply a unique lease ID (1–128 ASCII letters, digits or `._:-`), the box's **source IP as seen by the host**, a four-digit PIN string and an integer lifetime of 1–120 seconds within the lease. Set `entryType` to `game` or `desktop`. Omission defaults to `game` for existing controllers. A successful open returns HTTP 201 with `{"status":"waiting"}`. Then notify the box it can pair. |
| `GET /api/denbar/pairing-window?sessionId=<id>` | Check `entryType` against the lease while waiting or retrying. States are `waiting`, `pairing`, `paired`, `failed` and `expired`. On `paired`, persist the returned `clientUuid` with its role. An absent window returns 404, including after the window closes or the host process restarts. |
| `GET /api/clients/list` | Reconcile the recorded lease with the matching `uuid`, `enabled:true` and `entryType` in `named_certs`, including after a controller restart. Treat a missing or different role as an unconfirmed binding. |
| `DELETE /api/denbar/pairing-window` | Send `{"sessionId":"<id>"}` to close the window. Previously granted client trust survives closing the window. |
| `POST /api/clients/unpair` | At lease end send `{"uuid":"<clientUuid>"}`. HTTP 503 with `status:false` signals a storage failure. The running host disabled the certificate and requested stream termination, but the old grant may remain on disk. Keep the node drained and the edge ACL closed, repair state storage and retry the **same UUID**. Require `status:true`, absence of the UUID from the list, stream termination and rejected reconnect before admitting another lease. |

An open conflict returns HTTP 409. Reconcile the current lease, running app,
pending requests and existing trust before retrying. Temporary state mode
(`-1`) also rejects managed windows with HTTP 409. Drain the node and restart
with writable, persistent host state. The source IP selects a candidate.
Trust is granted only after Moonlight proves knowledge of the PIN and
possession of its certificate key. With that certificate the box can discover,
launch, or resume only its authorized entry and report the first presented frame.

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

Before restoring a state backup, drain the node and close lease access at the
edge. An older backup can reintroduce a revoked UUID. Reconcile every restored
client against current leases and verify revocations before reopening access.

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
