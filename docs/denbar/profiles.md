# Denbar host profiles

The authenticated management page `/denbar` edits a complete host policy. It
uses the existing Sunshine administrator account and CSRF rules. Clients receive
only the downloaded `host-profile.json`; they do not need the administrator
password, server private key or pairing database.

## Authority and media modes

`denbar-profiles.json` lives beside the Sunshine configuration file selected at
startup. Its envelope contains `schemaVersion: 1`, `activeProfileId`, and a
`profiles` array with unique IDs. A profile has this shape:

```json
{
  "schemaVersion": 1,
  "id": "intel-lab",
  "revision": "draft",
  "capture": "ddx",
  "encoder": "quicksync",
  "adapterName": "Intel(R) UHD Graphics 730",
  "outputId": "",
  "requireHardware": true,
  "allowExperimental": false,
  "allowedModes": [
    {
      "codec": "hevc",
      "width": 1920,
      "height": 1080,
      "fps": 60,
      "maxBitrateKbps": 40000,
      "qualification": "Experimental",
      "qualificationId": ""
    }
  ]
}
```

The server generates a new revision when applying the profile. `encoder` is
`quicksync` or `nvenc`; `capture` is `ddx`. Empty adapter/output fields request
automatic selection, whose actual identity must still be observed. An explicit
adapter or output must match the device that is actually used.

Modes are complete tuples, not independent lists of resolutions and frame rates.
The client must request an enabled codec, width, height and frame rate exactly;
its bitrate must be positive and within that tuple's limit. Bounds are even
dimensions from 320x240 through 3840x2160, 1–560fps and 1–200,000Kbps. These are
validation bounds, not hardware performance claims. H.264 is a compatibility
codec. HEVC Main, 8-bit, 4:2:0 and SDR is the common phase-one candidate.

An active phase-one profile accepts SDR 4:2:0 only. At startup and on each
launch the host still checks the current output, encoder and SDR keyframes
for the base codecs. It skips the optional HDR and 4:4:4 checks and clears
those capability flags before advertising formats. The actual negotiated
stream and the hardware identity still require separate runtime validation.
Unmanaged sessions retain the full set of probes.

Every new mode starts as `Experimental`. A controlled test may explicitly set
`allowExperimental: true`; neither startup nor playback promotes it to
`Verified`. A Verified entry requires a `qualificationId` referring to retained
hardware and client evidence. Administrators must not invent this evidence.
Setting `requireHardware: false` does not enable software fallback in phase one.
Ordinary upstream behavior remains available when no Denbar profile is present.

Only enabled modes are exported. With experiments disabled and no Verified
entries, `host-profile.json.allowedModes` is empty. Its four top-level fields are
`schemaVersion`, `hostId`, `profileRevision`, and `allowedModes`. Revision is an
out-of-band configuration correlation field; ordinary Moonlight requests do not
carry it. The server validates the actual negotiated parameters.

## Applying and recovering configuration

`POST /api/denbar/profiles/apply` accepts an object with `expectedRevision` and
`profile`. Initial setup uses an empty expected revision. A stale revision or
occupied host returns conflict. Authentication, CSRF, schema and admission
checks precede writes. Unknown fields, duplicate JSON keys and unsupported
versions are rejected.

Applying a profile does not hot-edit the running video configuration. The host
holds the shared configuration gate, writes a durable journal containing the
previous and candidate profile bytes, atomically replaces the profile file, and
requests the existing platform restart. HTTP 202 means **restart pending**.
The page reports success only after the new revision is running and all startup
prerequisites have been confirmed. A saved profile is not proof of successful
media negotiation or performance qualification.

The journal transitions from `prepared` to `trying` before a candidate is used,
then to `committed` after encoder validation and all four listeners are ready.
An unconfirmed candidate on the next startup restores the exact previous bytes.
Failed first setup restores the original absence of a profile. Explicit rollback
is journaled as `rollingBack` and can finish after a subsequent process restart.
A committed marker that could not be deleted never causes rollback.

An OS file lock prevents two processes from recovering the same journal.
Unexpected profile/journal edits fail closed and retain evidence. Do not delete
the journal to suppress an error. Stop the isolated instance, preserve the
profile and its `.journal`/`.status` siblings, and use the deployment recovery
procedure to restore a known configuration. A valid committed profile that
fails hardware initialization can be replaced through the management page while
transport admission remains closed.

Profile transactions do not write `sunshine.conf`, pairing state, credentials
or private keys. Supported video settings are overlaid after ordinary config
and CLI parsing at startup. The ordinary configuration page shows effective
profile values; attempts to change those values there are rejected. Saving
unrelated settings preserves the underlying video values for later rollback.

## Client handoff and diagnostics

Download `/api/denbar/host-profile` and copy it into the client's SettingsStore.
Supply the physical LAN address separately and pair through the standard
Moonlight flow. Do not copy the server administrator password to the client.

Authenticated `/api/denbar/diagnostics` separates the original request, actual
device selection and successful encoder configuration. `targetFps` and encoder
bitrate are configured values, not measured unique-frame throughput or physical
presentation rate. Unobserved values remain empty/null. Preserve the server's
`runId` in the corresponding client report; no new Moonlight wire field is used.

Current hardware and validation limits are recorded in
[the baseline](build-baseline.md). In particular, localhost video reception,
an approximately 60Hz display, or a successful hardware probe does not qualify
1440p240. That gate requires dynamic frame IDs and real hardware measurements.
