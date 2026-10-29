# Denbar Windows build baseline

This record starts from `72e4488ecf772e9d64bce8e0621d330d013c4a16` on
`codex/denbar-stream-integration`, with Sunshine parent
`d0b4a88ef727f8dabf80cc970a14739b55c885de`. The checkout was clean on arrival.
All 47 recursive submodules matched their recorded gitlinks. No upstream merge,
reset, submodule remote update, push, service replacement or driver installation
was performed during inventory.

## Sources and dependencies

`dependencies.lock.json` records the source tree, toolchain and binary provenance.
`validation/host-inventory.json` records the physical host without serial numbers,
MAC addresses, account names, credentials or certificates. LAN connection details
and logs containing local paths belong in the ignored local execution directory.

MSYS2 was absent. The official `2026-09-27` base archive was SHA-256 verified and
extracted into the previously absent `C:/msys64`. Build dependencies are installed
once and retained in `C:/msys64/var/cache/pacman/pkg`; normal builds do not refresh
package databases or upgrade packages. Keep that cache together with the lock
manifest when archiving this toolchain. A new machine must verify package hashes
and signatures before restoring the recorded package set.

FFmpeg comes from the existing build-deps gitlink's exact release
`v2026.1017.131201`, with its published SHA-256 checked before extraction. Supply
`FFMPEG_PREPARED_BINARIES` explicitly: this avoids the upstream fallback to a
moving latest release. Retain the downloaded archive; do not replace server
FFmpeg with the client's MPP or ffmpeg-rockchip dependency choices.

References: [MSYS2 archive installation](https://www.msys2.org/docs/installer/),
[uv installation](https://docs.astral.sh/uv/getting-started/installation/), and
the checked-in [upstream build instructions](../building.md).

## Commands

Run from the repository root. Use native Windows Node.js, not MSYS2 Node.js.
Ensure its directory is on the UCRT64 shell's PATH, together with `.venv/Scripts`.

```powershell
uv sync --locked
uv sync --locked --group docs
& 'C:\msys64\msys2_shell.cmd' -defterm -here -no-start -ucrt64 -c 'cmake -S . -B cmake-build-denbar -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTS=ON -DBUILD_DOCS=ON -DSUNSHINE_PUBLISHER_NAME=Denbar -DSUNSHINE_PUBLISHER_WEBSITE=https://github.com/TangChengLin/denbar-stream -DSUNSHINE_PUBLISHER_ISSUE_URL=https://github.com/TangChengLin/denbar-stream/issues -DFFMPEG_PREPARED_BINARIES=E:/VisualStudioCodeProjects/denbar-stream/cmake-build-denbar/_deps/ffmpeg-v2026.1017.131201/ffmpeg'
& 'C:\msys64\msys2_shell.cmd' -defterm -here -no-start -ucrt64 -c 'cmake --build cmake-build-denbar --parallel 4'
& 'C:\msys64\msys2_shell.cmd' -defterm -here -no-start -ucrt64 -c './cmake-build-denbar/tests/test_sunshine.exe --gtest_color=no'
npm test
uv run --locked lb-update-clang-format
```

Pin native Git with `-DGIT_EXECUTABLE="C:/Program Files/Git/cmd/git.exe"`
and native npm with `-DNPM=<absolute-native-npm.cmd>` when configuring from
UCRT64. This avoids recursively inspecting submodules with MSYS Git and mixing
POSIX Node paths with the Windows executable. Use `--parallel 2` on this 16 GB
host when building the full release alongside other work.

Documentation uses the existing pinned `third-party/dockle` gitlink through the
locked `docs` Python dependency group. From UCRT64 with native Node and the
virtual environment on PATH, prepare the theme's locked assets and build:

```sh
npm --prefix third-party/dockle ci --ignore-scripts
npm --prefix third-party/dockle run sync:highlighter
npm --prefix third-party/dockle run sync:lucide
export PYTHONPATH="E:/VisualStudioCodeProjects/denbar-stream/third-party/dockle/src"
cmake --build cmake-build-denbar --target docs
```

The explicit asset commands avoid the upstream theme prebuild hook's recursive
submodule update. They do not change a gitlink or dependency declaration.
`uv run --locked` without `--group docs` can remove the optional docs group;
restore it with `uv sync --locked --group docs` before the next documentation build.

Use `cmake-build-denbar-release`, `Release`, `BUILD_TESTS=OFF` for performance
qualification. A test build's coverage instrumentation is not a release result.

## Evidence and remaining gates

| Check | Result |
| --- | --- |
| Branch, remotes, clean checkout, 47 gitlinks | Confirmed at handoff |
| Python locked environment | Passed with uv 0.13.6 / CPython 3.14.10 |
| Initial Web suite | 211 passed, one existing CRLF fixture failure |
| Web suite after fixture portability correction | 212/212 passed, exit 0 |
| Native configure/build/tests | Exit 0; 876 tests, 865 passed, 11 conditional skips |
| Standard Moonlight | Official portable 6.2.0; retry paired and received HEVC Main 1920x1080@60 video over localhost |
| RK3576 reference tool / denbar-shell | Awaiting the other machine |
| Actual Quick Sync | Live session created hevc_qsv; display capture 2560x1440 at approximately 59.9506Hz |
| Audio and input | Audio failed: no default output endpoint; input end-to-end pending; gamepad driver absent |
| 1440p240 and RTX30/RTX50 | Not qualified; current UHD730 output is about 60Hz |

The initial Web failure was `ExternalAudio.test.js`, whose literal LF-only
documentation split failed with Windows CRLF. Commit `d4a286aa` accepts both
line endings without changing product behavior. Original and corrected test logs
are retained under the ignored plan execution directory.

Native skips were the workflow-specific tray initialization, licensed Virtual HID
gamepad integration, NVENC and AMF on this Intel-only host, and seven external
command fixtures unsupported on Windows. No failing native test was disabled.
The baseline Quick Sync encoder integration test passed in 2,164 ms.

The first standard Moonlight pairing attempt reported a PIN mismatch. The
official 6.2.0 client constructs a binary SHA-256 AES key through a NUL-terminated
string; this attempt's digest had a zero byte at offset 1. The client therefore
truncated its key. The management request's 3-second timeout also expired before
the complete handshake deadline. A fresh pairing with a 15-second management
timeout succeeded; Sunshine's authenticated client list contains the paired
client. No server pairing protocol change was needed. See the
[official client implementation](https://github.com/moonlight-stream/moonlight-qt/blob/v6.2.0/app/backend/nvpairingmanager.cpp#L212).

The standard client subsequently connected to Desktop with HEVC Main, requested
1920x1080 at 60fps and 20,000Kbps, and received and decoded its first video packet.
The server created `hevc_qsv`, captured 2560x1440 and adjusted capture to the
physical display's approximately 59.9506Hz. This confirms a localhost video
transport, not distinct-frame throughput, physical presentation or LAN acceptance.
The server could not initialize WASAPI capture (`0x80070490`, no default audio
endpoint), and the client had no default playback device. Input and audible
playback remain unverified. The client was stopped without cancelling Desktop.

mDNS also selected a virtual interface for the discovered record, although pairing
and this video connection used loopback. The physical LAN address must be supplied
explicitly for the remote-client test; LAN access remains unverified.
Windows also requested network access authorization; no firewall policy was
changed by the agent. The user subsequently handled that Windows prompt. Configuration, keys and logs for the isolated instance are
under the ignored `runtime-baseline` directory, separate from any installed service.

Do not infer actual encoder, HEVC level, presented frame rate or input-to-photon
latency from requested settings. Publish those only after observing the real
media path. No candidate mode is Verified at this stage.
