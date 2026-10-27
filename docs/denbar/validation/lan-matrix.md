# LAN qualification matrix

All media modes remain **Experimental**. No 1440p240 combination is qualified.
The server development host has UHD 730 and an approximately 60 Hz display.
Loopback evidence cannot substitute for physical LAN, RK3576 presentation or
input-to-photon measurements.

| Host GPU | Standard desktop Moonlight | RK3576 moonlight-embedded | denbar-shell product |
|---|---|---|---|
| Intel UHD 730, driver 32.0.101.6129 | 6.2.0 loopback HEVC Main 1080p60 video received and visually observed; audio/input/LAN pending | Pending: board unavailable | Pending: client on another machine |
| RTX 30, exact model pending | Pending: hardware unavailable | Pending: hardware unavailable | Pending: hardware unavailable |
| RTX 50, exact model pending | Pending: hardware unavailable | Pending: hardware unavailable | Pending: hardware unavailable |

The loopback baseline used real `hevc_qsv`, captured 2560x1440 at approximately
59.9506 Hz and negotiated 1920x1080 at target 60 fps. The host has no active
Windows render audio endpoint. Tests of Opus software encoding or service
status do not establish live audio capture/playback. No keyboard, mouse or
gamepad end-to-end result is claimed.

## Shared evidence

The authenticated diagnostics API supplies a new `runId` for each admitted
launch/resume. Preserve that value in the client report; obtain a fresh
`host-profile.json` after a revision change. Pair through standard Moonlight
and share only the host address/ports and public capability file. Keep PINs,
private keys and server administration credentials out of Git and reports.

`tools/denbar/collect-session-report.ps1` reads saved diagnostics, the hardware
inventory and optional client/dependency/frame-sample evidence. It writes a new
schema-1 JSON report, rejects mismatched run IDs and never changes qualification.
The collector checkout is recorded separately from the running server. Without
a build fingerprint in the saved diagnostics, server source and dependency
fingerprints remain null; a checkout HEAD is not runtime evidence. New builds
refresh the source revision, dirty state (including tracked submodule changes)
and dependency-lock digest before each build. Generated provenance is only
rewritten when its content changes.
The schema is `result.schema.json`; in a source checkout with locked npm dependencies,
validate output with `node tests/denbar/validate-report.mjs REPORT`.
Missing evidence is null/unknown, including presenter backend,
QPA, owner, fourcc/modifier and actual parsed bitstream information.

Server `stageLatency` is one run's first observed event offsets in microseconds
from reservation (`reservedUs = 0`) on `server-steady`. `negotiatedUs`,
`encoderCreatedUs` and `errorUs` stay null until observed. Repeated encoder
creation does not replace the first event; a new run resets all offsets. These
are server startup intervals, not network, presentation or input-to-photon
latency, and do not define a percentile population. Older snapshots leave the
entire object null.

Frame input format is `{schemaVersion:1, runId, windows:[...]}`. Each window
contains `layer`, `frameIdSource`, `clockDomain`, `startNs`, `endNs`,
`sequentialFrameIds` and `samples`. A sample contains integer `frameId`, integer
`timestampNs`, matching `clockDomain` and optional nonnegative `latencyNs` from
the same measured time domain. Use decoded dynamic counters or physical
measurement evidence, not repeated static frames or packet sequence numbers.
Supported layers are captured, encoded, received, decoded, submitted, presented
and physical. A timestamped submit is not proof of presentation.

Windows are half-open `[start,end)`. Distinct IDs count once; duplicate samples
are separate. Reordered IDs remain observations and are counted as reordered.
Clock rollback and mismatched domains are invalid samples, never negative
latency. Missing sequential IDs are counted only inside the observed min/max
monotonic span when explicitly enabled. Reordering, wrap and reset leave drops
unknown unless a separate epoch-aware source is provided. This is not proof of
frames lost before or after that span. Percentiles use nearest rank over the actual sample set;
empty sets remain unknown. Cross-machine timestamps are not subtracted without
independent clock calibration.

## Remaining real gates

- Run 30 minutes of dynamic frames; every 60-second window must reach at least
  99% of target distinct presentation rate with p99 interval at most two refresh
  periods. Repeat with the product's real Qt menus, prompts and effects.
- Run two hours of thermal steady state, 100 menu/foreground transitions and
  20 disconnect/reconnect cycles; preserve resource-growth and recovery evidence.
- Measure input-to-photon using high-speed photography or a photodiode. Initial
  engineering targets are p95 ≤35 ms and p99 ≤50 ms, subject to documented
  measurement calibration.
- Record exact RTX models and drivers, RK3576 board/BSP/kernel/MPP libraries,
  Qt/QPA and the selected C0b/C5 presentation path. Requalify after a relevant
  dependency, driver or display-path change.
- Verify real audio and input on physical LAN; compare desktop Moonlight,
  embedded test tool and product separately. A tool success is not product
  acceptance.
- Pin the final release commit and hashes only after these gates and an approved
  deployment. No tag, push, merge or installed-service replacement is performed
  by the local development workflow.
