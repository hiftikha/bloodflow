# Bloodflow guide

**Use `cut` for lossless packet-aligned edits. Choose `smart` for frame-accurate H.264 cuts, including B-frames.** Both run in the same library. See the [quick start](../README.md#get-started) for the supported platform and a self-contained example. Homebrew installs the CLI as `bloodflow`. A checkout also provides `build/bloodflow` and `build/hflow`.

Use [encode and decode](workflows.md#encode-and-decode) to transcode a complete video, check playback frames or export pixels. See [editing workflows](workflows.md) for automatic routing, captioned cuts, Python, TypeScript and repeat exports.

## Lossless results

On an Apple M3 Max, keeping three short spans from a 160-second MP4 took 26.7 ms with Bloodflow, 49.5 ms with the faster FFmpeg command and 87.0 ms with FFTurbo. The absolute savings were 23 and 60 ms per invocation. Peak resident memory was 11.9, 27.7 and 280.4 MiB respectively. All three outputs contained the expected compressed video and both AAC tracks with exact packet timestamps.

Across three edit patterns the speedup was 1.47–1.85× against the faster FFmpeg configuration and 1.56–3.26× against FFTurbo. All exceeded the proposed FFTurbo speed and memory thresholds. None reached 2× against tuned FFmpeg. A C control running the same algorithm finished within 6% of Blood on each workload. The strongest evidence supports selective seeking and streaming with a small working set. The language choice alone does not explain the speedup.

[Measurements and thresholds](../results/measurements.md) · [Trial data](../results/bench.json) · [Test log](../results/check.log)

## Try it here

The built tools live in `build/`. Nothing replaces the installed FFmpeg or FFTurbo.

```sh
make fixtures
build/hflow cut .work/cut.mp4 clip.mp4 3200 6400 14400 17600 25600 28800
ffprobe -hide_banner clip.mp4
```

The times are integer milliseconds, expressed as start/end pairs. Each pair includes the start and excludes the end. This example joins three 3.2-second intervals. The native command refuses existing destinations, partially covered packets, gaps within retained media and dependent first video packets. It publishes the file only after the muxer closes successfully.

`build/hflow -i input.mp4 ...` forwards ordinary arguments to the installed FFmpeg. `build/hflow turbo ...` forwards arguments to FFTurbo. These modes launch the upstream programs. Both `cut` and `smart` invoke the native shared library. Native errors never silently switch engines.

## Smart cuts

```sh
make smart-test
build/hflow smart .work/reordered.mp4 edited.mp4 500 4500 7500 11500
# {"copied":192,"encoded":48,"surfaces":0}
```

This example keeps two four-second spans from a 30 fps source containing B-frames and two AAC tracks. The [Blood planner](../src/smart.blood) selects each picture whose presentation time falls in a requested interval. It rounds both boundaries up to the first frame at or after the specified time, using integer arithmetic. An interval must select at least one frame. A gap that excludes no picture is merged away.

- **Packet copying.** Bloodflow copies every complete group of pictures (GOP) byte for byte. It can also copy the first N pictures of an IDR group when its first N packets in decode order cover exactly those pictures. A B-frame referencing a later picture can prevent that optimization. Other spans are decoded from the IDR and re-encoded, which can lose quality.
- **Video workers.** The [scheduler](../native/schedule.h) starts up to two persistent workers per edit, based on the number of partial boundaries, core count, picture size and estimated memory available at startup. The [ordered queue](../native/pipeline.h) hands each job to an idle worker and writes completed pieces in timeline order. MP4 sample descriptions change at IDRs between original and re-encoded video.
- **Codec choice.** With sufficient headroom and libx264 available, automatic mode uses [streaming x264](../native/software.h) up to 720p and can pair one x264 worker with [VideoToolbox](../native/smart.c) up to 1080p. Larger frames use VideoToolbox. The number of workers and encoder assignment can vary with resources and scheduling, so compressed output can vary. The example counters above are from the benchmark machine.
- **Hardware surfaces.** `surfaces` counts frames handed directly between the hardware decoder and encoder as the same IOSurface-backed CVPixelBuffer. The remaining `encoded` frames used x264. Set `HFLOW_VIDEO=vt` to require the hardware path for every re-encoded picture. This avoids application-side pixel copies on that path. Compressed data, audio and driver internals are outside that guarantee.
- **Audio.** The [AAC adapter](../native/audio.h) rounds selected boundaries to the nearest audio sample per track. It copies tracks whose edges all align to 1,024-sample packets. The rest are decoded continuously and re-encoded once per track. Up to two serial queues run concurrently with video. Each track stays on one queue to preserve sample order. Worker errors prevent publication.
- **Memory.** The scheduler estimates a 16–96 MiB working budget from free and inactive pages, reserving eight frame equivalents per hardware worker and twenty per software worker. The video queue allows at most 12 pieces, 16 MiB of referenced packet payload and 256 pictures to encode. An oversized piece runs alone. The audio batch holds up to 256 packets or 1 MiB before waiting, with a single oversized packet allowed. The current input group, codec buffers, source indexes, muxer and OS services consume additional memory. Use `HFLOW_WORKERS=1` to limit video concurrency or combine it with `HFLOW_VIDEO=vt` for the smallest worker pool.
- **Limits.** Use a seekable, indexed MP4 with one zero-based, constant-rate, 8-bit 4:2:0 H.264 stream, four-byte NAL lengths and optional zero-based AAC tracks or MP4 timed text. Each closed group must start at an IDR, contain at most 4,096 frames and match the expected presentation and decode grids. Each hardware worker caps pending decoder pictures at 64. It rejects open GOP recovery points and changes in codec configuration, including those in mixed outputs passed back for further editing. For variable frame rate and HEVC, see the [optional FFmpeg route](workflows.md#choose-a-cut).

On the M3 Max, the two synthetic smart edits took **17% and 33% less time than FFTurbo** and used 86–92% less median peak process memory. The largest peak in the ten timed runs was 116.3 MiB. Both outputs scored above 99 VMAF. Files were 7–11% larger. Concurrency also used more process memory than the earlier serial Bloodflow build. The 128 MiB target applies to these workloads and excludes GPU and external service memory.

[Smart-cut measurements](../results/smart.md) · [Individual trials and commands](../results/smart.json) · [Serial baseline](../results/smart-serial.json) · [Stress results](../results/smart-stress.json)

## Swap providers in Blood

The [Blood demo](../examples/swap/src/main.blood) runs one call through five [providers](../src/backends.blood). The provider is chosen at the application boundary. Its caller only needs `hflow.Cutter`.

```blood
let rc = hflow.Cutter.keep(input, output, [3200, 6400, 14400, 17600, 25600, 28800])?
```

```sh
make test
build/demo auto   .work/cut.mp4 auto.mp4
build/demo native .work/cut.mp4 native.mp4
build/demo smart  .work/cut.mp4 smart.mp4
build/demo ffmpeg .work/cut.mp4 ffmpeg.mp4
build/demo turbo  .work/cut.mp4 turbo.mp4
```

Use preverified packet-aligned intervals with the two process providers. They inherit their tools' rounding, error handling and output behavior. FFmpeg receives an ffconcat manifest over stdin. FFTurbo receives `--fast-cut --audio copy`. The test runs all providers on the same fixture and compares each against the input. The three in-process providers use `std.mem.Arena` with `hflow.Media`, `hflow.SmartMedia` or both. For frame-accurate edits use `provide { hflow.SmartMedia, std.mem.Arena, hflow.Cutter.Smart }` around the same call. The two external providers require host process access. For a Git dependency, grant process access for the external providers, FFI for the native adapter and the four exported C callbacks. See the [package installation instructions](../README.md#use-it-in-blood).

For other languages, `make` generates `build/libhflow.dylib` and `build/hflow.h`. The exported `hflow_cut(input, output, keep_ms, count)` takes two NUL-terminated paths and an array of signed 64-bit millisecond values. Count is the number of values, twice the interval count. The smart editing function, `hflow_smart(input, output, keep_ms, count, &stats)`, writes the three video counters to an `hflow_CutStats` struct. Return codes are 1 for success, −1 for invalid or inexact edits, −2 for unsupported input or I/O failure, and 0 for a Blood runtime trap. The header describes pointer and thread requirements. This is a small C interface with no libav ABI compatibility claim.

The same header includes [hflow_encode and hflow_decode](workflows.md#call-the-library-directly). Both manage an entire video in one call. A return value of −3 signals a timestamp or frame count mismatch.

## Scope and design

- [Blood](../src/cut.blood) validates ordered, separated intervals, converts milliseconds into exact per-track ticks, requests a seek for each interval, checks continuity, and rebases timestamps. The cursor only emits packets wholly inside the requested spans.
- [The C adapter](../native/av.c) uses the installed libavformat, libavcodec and libavutil for container I/O, packet ownership, H.264 IDR inspection and output publication. It avoids buffering every compressed frame in the source. The [C control](../tests/control.c) uses the same adapter and CLI with a simplified loop limited to the benchmark's valid inputs.
- The strict `cut` path targets seekable local MP4 with one H.264 track, four-byte NAL lengths, no reordered frames, and optional AAC tracks. It requires one-tick time bases with numerator 1, unchanged muxer time bases, at most 32 tracks, and times from 0 to 2,147,483,647 ms. Starts must be IDR frames. Every track must begin and end each span on packet boundaries. Merge adjacent ranges before calling.
- Both paths leave scaling and other codecs to the upstream tools. Container metadata, chapters, gapless AAC joins, protection against corrupt payloads and playback on other devices are unproven. Identical compressed AAC packets can still sound different at a splice due to decoder history. The C adapter and external codecs remain outside Blood's safety checks.

## Reproduce

Tested on macOS 26.7.3 arm64 with Xcode command line tools, Python 3.15, pkg-config, Homebrew FFmpeg 9.1 with x264, x265, VideoToolbox and libvmaf, and FFTurbo 0.2.0 at revision `37de3c0`. Homebrew headers and libraries are expected under `/opt/homebrew`. Blood targets macOS 15 by default and the local FFmpeg libraries were built for macOS 26, so the linker warns. Older macOS versions have not been tested.

```sh
make setup       # Download and verify the project-local Blood 0.0.27 compiler
make             # Shared library, generated C interface and CLI
make test        # Blood VM, release, seeded tests and end-to-end checks
make split-bench # Twenty independent clips, including two FFmpeg baselines
make bench       # Lossless edits and upstream encoding baselines
make smart-test  # Frame selection, packet identity, decoded pictures and AAC timing
make smart-bench # Smart edits and full transcodes on two synthetic inputs
make smart-stress # Re-encode 600 + 240 frames and enforce the 128 MiB RSS target
make upstream    # Pinned FFmpeg build and FFTurbo's original verifier
make bitrate     # Three reproductions of FFTurbo T25
```

Run these serially. The upstream runner returns a failure when either suite fails. The optional `SAMPLES=/absolute/path/to/fate-suite make upstream` enables the external FFmpeg sample corpus. Without this directory, the runner inventories the extra targets and marks them excluded. No sample download is implicit. The default verifier runs the installed FFTurbo executable against the pinned test source. Set `FFTURBO` to another compatible binary to check it.

## What was verified

- [Full-file codec tests](../tests/codecs.py) compare decoded bytes with FFmpeg, check lossless H.264 round trips, compare video timestamps with AVFoundation and verify copied AAC packets, converted PCM and Opus, captions and rotation. Native commands run with an empty executable search path. The suite covers software and VideoToolbox codecs, variable frame rates, short writes, truncated Y4M pipes and destination conflicts.

- [FFmpeg FATE](https://ffmpeg.org/fate.html) ran against a [separate pinned build](https://github.com/FFmpeg/FFmpeg/tree/74e4393595cf2b5857f0da925c4e0dd74ea306e5). All 3,062 enabled targets passed, including the hardware target. Another 2,737 in this configuration require external samples and were excluded. [Inventory](../results/fate.tsv) · [Configuration](../results/fate.json)
- [FFTurbo's 28 test groups](https://github.com/davidondrej/ffturbo/blob/37de3c02b600750583d90e30f25d0396c25e3097/tests/verify.sh) reported 51 checks passed and one failed. T25 requested 20 Mbps HEVC on low-motion material. Three follow-ups yielded 1.84–1.89 Mbps against the test minimum of 10 Mbps. [Verifier log](../results/ffturbo.log) · [Reproductions](../results/bitrate.csv)
- The upstream suite counts apply to their own engines. Bloodflow's [cursor tests](../src/cut_tests.blood) exhaust 63 nonempty selection masks × 64 keyframe layouts for six unit packets and run 512 seeded two-interval timelines. This is bounded testing. There is no universal correctness proof.
- [Integration checks](../tests/check.py) verify track configuration, SHA-256 per compressed packet, exact rational PTS, DTS, duration, sync flags and order, then decode all streams with FFmpeg. [AVFoundation](../tests/decode.swift) independently checks video decode, frame count and presentation time. Error cases cover truncated media, unsupported codecs, B-frames on the strict path, invalid edits, existing destinations and simulated disk exhaustion.
- [Smart planner tests](../src/smart_tests.blood) exhaust interval intersections on an eight-frame grid and check 512 seeded boundaries at 30000/1001 fps. [Smart media tests](../tests/smart.py) compare selected pictures against an independent frame-index reference, require bit-exact complete GOPs, check at least 32 dB luma PSNR on every re-encoded frame and compare decoded audio windows and track durations. Cases include safe and dependent prefixes, several cuts within one group, fractional-rate video, open GOP rejection, hardware-only workers, short writes and an AAC discontinuity. The [stress test](../tests/smart_stress.py) retains a one-second span inside every GOP so that no picture can be copied. It checks 20 successive groups at 1080p and eight at 720p.

## Measurement method

[The harness](../tests/bench.py) uses generated clips only. The 32-second 1080p source has closed 48-frame GOPs at 30 fps and two 48 kHz AAC tracks. The 160-second version repeats the video with a continuous timestamp grid and freshly generated audio. This isolates discarded input length. The two 32-second cases keep 30% and 85% of the source. The long case keeps 6%.

Each fresh process is timed from spawn through exit with a monotonic clock. The order is shuffled each round with a fixed seed. One warm-up per command is excluded. Wall time includes executable startup, reading and writing. Peak RSS comes from macOS wait4 and excludes external GPU or system service memory. No cold-cache reset or fsync is imposed. The final output of each command is checked outside the timing loop. The FFmpeg command receives a prebuilt manifest. The additional FFmpeg run disables outer stream discovery. The original sequential scan is retained as [exploratory data](../results/linear.json).

The original scaling and off-keyframe baselines in `make bench` use upstream engines only, with five timed rounds and full-frame VMAF against the decoded source after applying the requested transform. For synthetic sources, both paths are explicitly labeled limited-range BT.709 before scoring to prevent an implicit RGB conversion. These results do not establish quality parity on real footage.

The separate [smart benchmark](../tests/smart_bench.py) compares the same off-keyframe edits across Bloodflow, FFTurbo and two FFmpeg encoders. For your own application, check representative camera and screen recordings on the intended playback devices.


## Batch exports

[`hflow.split`](../src/split.blood) takes an input path, an array of destination paths, and one start/end pair per path. It checks the plan before invoking the first provider. Empty, duplicate or input-matching output strings fail. Only exact path strings are compared. Keep ranges ordered and nonoverlapping, and use distinct files. Adjacent intervals may share a boundary. The chosen provider writes one clip at a time. Each native call reopens the source and releases its resources before the next call. A failure stops the batch and leaves earlier successful files in place.

[`hflow.split_native`](../src/split.blood) shares the input demuxer across strict packet-aligned clips. It requires `Media` and `std.mem.Arena`. The CLI uses it for explicit splits. The [workflow guide](workflows.md) also covers timed splitting, sessions and silence removal.

The [original benchmark](../tests/split_bench.py) extracts 20 intervals of 3.2 seconds at eight-second spacing from the 160-second source, starting at 1.6 seconds. Each timed job starts one process. Bloodflow uses its native provider. The single-input FFmpeg command scans once with 20 output trims. The seek variant opens 20 trimmed inputs with separate stream mappings. Both use stream copy and disable stream discovery. A seeded shuffle orders seven rounds after a warm-up. Wall time and peak RSS are independent medians. No extra time for validation is included.

Every final output is compared with its source interval for packet bytes, timestamps, sync flags, stream layout and duration. The verifier also decodes each output with FFmpeg and checks the video with AVFoundation. Each clip has 96 video packets and 150 AAC packets on each of two tracks. [Raw commands, trials and counts](../results/split.json)
