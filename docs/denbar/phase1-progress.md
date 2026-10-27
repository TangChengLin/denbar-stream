# Phase-one implementation progress

The approved plan was executed inline by the primary agent on
`codex/denbar-stream-integration`, starting from `72e4488e`. Read-only assistants
reviewed lifecycle, hardware selection, recovery, deployment and reporting.
No upstream refresh, gitlink update, push, master merge or installed-service
replacement was performed. All 47 recursive gitlinks still match the lock.

## Task outcomes

| Task | Implemented and verified | Remaining real gates |
|---|---|---|
| S1 | Fixed UCRT64 toolchain/packages/FFmpeg; baseline native and Web suites; standard Moonlight 6.2.0 pairing and live HEVC video; 600-frame dynamic reference source checked | Live audio, input and physical LAN; RK3576 tool/product comparison |
| S2 | Authoritative profiles, strict tuples, revision conflict, authenticated/CSRF management, public capability export, Vue editor; journalled atomic recovery preserves pairing/configuration | Qualification remains Experimental |
| S3 | Actual DXGI capture/encode identities and QSV hardware session validation; no profile fallback; real unavailable NVENC and unresolved output roll back to working QSV | RTX 30/50 and multi-GPU hardware; physical disabling of the current QSV device |
| S4 | One shared admission/configuration authority, reservation generations, real RTSP validation, partial worker failure cleanup, certificate-specific revocation, ordinary restart exclusion | Two physical clients, 20 LAN reconnect cycles and long-running resource checks |
| S5 | Read-only ownership/port/ACL preflight, rollback procedure, packaged tools/docs/license and ZIP content/hash inspection | Fresh/repeated machine installation, installer failure rollback, upgrade/uninstall retention |
| S6 | Shared runId, actual media/configuration/build evidence, first-stage monotonic timing, typed reports, dynamic-frame statistics and explicit unknowns | Three GPU families, RK3576/product C0b/C5/C9, 30-minute dynamic-frame and two-hour thermal gates, 100 menu transitions, physical input-to-photon |

S2/S3/S4 shipped as one coherent source commit because startup policy,
admission and actual encoder validation must be connected before use. Pure
logic and integration regression tests were introduced incrementally; the
ignored execution directory retains failing-before/passing-after evidence.
No unchecked physical gate is implied by completing the implementation.

## Validation

- Native: 967 tests, 956 passed, 11 conditional skips, zero failures (29.060 s).
  Skips are the existing tray workflow, licensed Virtual HID, unavailable
  NVENC/AMF and seven Windows-inapplicable external command fixtures.
- Web: 13 files, 224 tests passed, including 12 profile-management cases.
- PowerShell: deployment inventory 16 checks, real backup ACL 3 checks,
  collector 24 checks and frame statistics 15 checks passed. JSON schema
  validation rejects extra credential fields and unearned qualification.
- Doxygen/Dockle: 1185 HTML pages built with strict checking. Locked uv docs
  dependencies and explicit pinned theme assets are documented in build-baseline.md.
- Native formatting: `uv run --locked lb-update-clang-format`, inspected with
  no unrelated source changes. CMake lint passed on LF-normalized read-only
  copies using four-space indentation and 240-column limits; the linter's
  auto-line-ending path crashes on this tool version. CMake configuration and
  Ninja builds passed; no build-system test project was invented.
- Denbar source coverage: lines 97.9% (833/851), functions 100% (86/86), branches
  58.4% (1388/2376). This is not 100% changed-code coverage. Remaining source
  lines include real OS/COM failure paths and generation exhaustion; gcov branch
  totals also include C++ exception edges. Coverage builds are not performance builds.

The last full run exposed a Windows timer-test assumption: an already-expired
Asio timer need not be dispatched by its first nonblocking poll. The test now
waits to a bounded deadline and checks reservation success before dereferencing.
The timer case then passed 100 consecutive repetitions and the full suite
passed. Failure logs remain preserved; no production check or test was disabled.

Independent final review found stale configure-time provenance and acceptance
of empty source fingerprints. Both were fixed and re-reviewed. Build provenance
now refreshes before each build without rewriting unchanged generated content.
The schema review also led to stricter rejection of null hardware entries.

## Local commits

- `d4a286aa`: Windows CRLF portability of the existing Web documentation fixture.
- `0fbdbb7a`: S1 toolchain, dependency and hardware baseline.
- `762c3857`: S2/S3/S4 profile authority, hardware selection and session lifecycle.
- `ad243352`: S5 deployment verifier, backup checks and packaging documentation.
- `5563867f`: deterministic Windows timer expiry regression.
- `d2c0c05f`: S6 correlated reports, measured stage timing and build provenance.
- `ffae633a`: locked documentation tools and reproducible theme preparation.

## Observed runtime behavior

On UHD 730 driver 32.0.101.6129, the isolated Release host used DDX and actual
hardware `hevc_qsv`. Standard Moonlight requested HEVC 1920x1080, target 60 fps,
20,000 Kbps; the successful encoder used 14,987 Kbps after protocol overhead.
The display was 2560x1440 at approximately 59.9506 Hz. These are observed device
and encoder settings, not a distinct-frame rate or physical presentation result.

Applying a valid profile restarted and confirmed only after encoder/listener
readiness. Selecting unavailable NVENC or an unresolved output restored the
previous profile bytes and restarted to QSV. User configuration, pairing state
and credentials retained their five original hashes. With a real client active,
profile apply, ordinary config save and restart all returned HTTP 409. Abrupt
disconnect released admission and retained Desktop; standard Moonlight resumed
it with a different runId and decoded video again.

The host has no active Windows audio render endpoint (default endpoint lookup
fails with 0x80070490), so capture and audible playback did not pass. Keyboard,
mouse and gamepad end-to-end input remain unverified. No input driver was
installed. The user handled the Windows network authorization prompt; physical
LAN reachability still needs a client on the other machine. Initial baseline
video was visually observed; later runs are supported by server and decoder
logs. A later desktop screenshot recheck was unavailable because the UI helper
returned stale window IDs, so no new visual observation is claimed.

## Client handoff and next work

Local client material is under `cmake-build-denbar-release/interop`: connection
and pairing instructions, public `host-profile.json`, correlated report and
dynamic reference source with its hash/bitstream description. Private credentials,
certificates and unsanitized logs remain in the ignored runtime directory.
The package manifest records exact binary/ZIP hashes and the embedded build
revision; runtime evidence must not be replaced by the collector checkout HEAD.

For the next physical client run, obtain a fresh public profile, launch its
complete allowed tuple, then have the host operator export diagnostics and pass
the new runId to the client report. Return board/BSP/kernel/MPP/Qt/QPA versions,
dependency-lock digest, presenter backend/owner/fourcc/modifier, C0b comparison
and C5 selection. Supply per-layer decoded dynamic frame IDs with calibrated
clock domains for C9. The saved loopback runId must not be reused for that run.

1440p240 remains unqualified on every matrix row. Real dynamic frames and
hardware measurements, including the product's Qt UI, are required before any
Verified mode or release tag. Deployment and publishing await the user's
separate instructions; the current ZIP is a local development artifact.

## Final portable-package smoke test

The clean source package is `ffae633a97304a85354d6927a0c8b85500e3c409`.
CPack removes symbols, so the packaged executable was tested separately from
the unstripped build output. The unpacked ZIP started with the preserved profile
and pairing, standard Moonlight decoded live HEVC video, all three busy mutation
checks returned 409, and disconnect released admission while retaining Desktop.
No installer or service script ran. The isolated packaged host remains idle and
available for the next client; only the test client was stopped.

- Portable-package runId: `4C86E9320FCAEEFAF472334AF3634A58`.
- ZIP SHA-256: `df54310e0e46eb6e1a88de445ca6b4182f4dd4a08a4a4ed1eaee563799067288`.
- Tested packaged EXE SHA-256: `40c1b516bc4e527e7ce7e86b60ad96c96f889531d62ecdf3265c71c6c7b8d3ee`.
- Report, public capability, hash manifest and connection guide are in
  `cmake-build-denbar-release/interop/4C86E9320FCAEEFAF472334AF3634A58/`.
- JSON schema validation passed against the actual report. It retains the
  embedded clean source fingerprint and does not infer physical measurements.

The final progress/checklist commit is documentation only; it does not change
the source revision embedded in this tested development package.
