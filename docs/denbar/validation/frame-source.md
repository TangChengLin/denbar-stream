# Shared dynamic frame-counter source

`frame-source.json` describes the generated 10-second 1080p60 HEVC file and its
SHA-256. The ignored local execution directory contains
`frame-counter-1080p60.mp4`, `generate-source.sh`, `verify-source.py`, the original
encoder log and ffprobe JSON. Transfer that exact file to the client machine and
verify its hash before comparing presentation paths. No binary is committed.

The top 64 rows encode the actual source frame index in 32 horizontal bands,
60 pixels per band, least significant bit on the left. Black is zero and white
is one. Decode each band's luma at its center; threshold halfway between black
and white. The lower picture is moving FFmpeg testsrc2. This makes duplicated or
missing content observable independently of the decoder or renderer's callback
counter. The file contains indices 0 through 599, with all 600 independently
recovered from decoded video and no duplicate indices. When looping, record the
loop generation separately; do not mistake index wrap for a new transport epoch.

Generation used the pinned server FFmpeg archive and this filter graph:

```text
testsrc2=size=1920x1080:rate=60:duration=10,
geq=lum='if(lt(Y,64),if(bitand(N,pow(2,floor(X/60))),235,16),p(X,Y))':cb='p(X,Y)':cr='p(X,Y)'[v];
sine=frequency=440:sample_rate=48000:duration=10[a]
```

Encode `[v]` with `libx265`, `ultrafast`, `yuv420p`, `Main`, target `20M`,
`pools=2:frame-threads=1:bframes=0:rc-lookahead=0:keyint=60:repeat-headers=1`.
Encode `[a]` as 48kHz stereo AAC and mux MP4. The bundled build does not include
the lavfi input device; use `-filter_complex` with these source filters instead.
The emitted HEVC level is 123 (4.1) and measured file video bitrate is
20,475,041 bit/s. These are offline-file parameters. Sunshine's live video and
Opus audio parameters require their own session report.

Verification decodes the top strip using
`crop=1920:64:0:0,scale=32:1:flags=area,format=gray`, requests raw gray output,
and checks every recovered integer against its zero-based position. Expected
output is exactly 600 × 32 bytes.

The software encoder's generation speed is unrelated to host hardware encoder
performance. Neither successful file decode nor 60fps source integrity qualifies
1440p240, display presentation, audio playback, network transport or input latency.
