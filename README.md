<div align="center">

<img src="docs/assets/bloodflow.svg" alt="Bloodflow" width="430">

**Cut video in Blood. Keep the good parts.**

[Get started](#get-started) · [Examples](#examples) · [Benchmarks](#benchmarks) · [Guide](docs/guide.md) · [Blood](https://blood-lang.org)

</div>

> [!WARNING]
> Bloodflow is experimental. The native cutter targets Apple Silicon Macs and indexed H.264 MP4 files. Test your footage and playback devices before relying on it.

Bloodflow turns time ranges into video clips. Keep three moments from an interview in one highlight, or export twenty separate replays in a single process.

- **Lossless cuts.** Copy the original video and AAC packets when every track lines up. Bloodflow checks each range and rebuilds the timeline.
- **Frame-accurate cuts.** Start between keyframes. The smart cutter copies independently decodable sections and re-encodes the video boundaries that need it.
- **One call, five providers.** Choose automatic native routing, packet copying, smart cutting, FFmpeg or FFTurbo at the application boundary. Your edit function stays the same.
- **Batch exports.** Open the input index once for a hundred packet-aligned clips.
- **Repeat edits.** Reuse previously encoded video boundaries in an [interactive session](docs/workflows.md#re-export-after-an-edit).
- **Captions and silence.** Carry timed text through cuts and preview quiet intervals before removing them.

## Get started

On an Apple Silicon Mac with Xcode Command Line Tools and [Homebrew](https://brew.sh), run the following.

```sh
brew install ffmpeg
git clone https://github.com/hiftikha/bloodflow.git
cd bloodflow
make setup
make example
```

The setup script verifies a pinned Blood compiler and installs it inside the checkout. The example generates a test video, keeps two four-second ranges and prints the path to the resulting MP4. Each run creates a fresh output directory.

```json
{"copied":192,"encoded":48,"surfaces":0}
```

That’s 240 frames. The cutter copied 192 and encoded 48. The last counter tracks frames passed directly between hardware decoder and encoder. It can change with the machine and available memory.

| Component | What you need |
|---|---|
| Native library and CLI | Apple Silicon macOS, Xcode Command Line Tools, FFmpeg under `/opt/homebrew` |
| Blood | Version 0.0.27, installed locally by `make setup` |
| Tests and comparisons | Python 3, pkg-config, FFTurbo, FFmpeg with libx264, VideoToolbox and libvmaf |

Tested on macOS 26.7.3 with an M3 Max and FFmpeg 9.1. See the [media constraints](docs/guide.md#scope-and-design) for codec and timestamp requirements.

## Examples

### Try the launch demo

```sh
make revise-example
```

[One Python session](examples/revise.py) exports 20 shots, trims 16 frames from shot ten, then restores the original cut. The example saves all three MP4s in a new directory under `.work`. It checks the unchanged video packets and compares every restored video packet and timestamp to the first export.

On the synthetic 1080p fixture, the revision reused 608 frames and encoded 16. Restoring the first cut reused all 640 frames. Reuse depends on [which boundaries are still cached](docs/workflows.md#re-export-after-an-edit). See the [repeat-export benchmark](#longer-edits-and-repeat-exports) for timings.

### Let Bloodflow choose

These commands use the current source checkout. They require Python 3 for clock syntax, silence detection and the optional fallback. The v0.1.0 tag contains the original strict and smart commands.

```sh
build/bloodflow trim .work/reordered.mp4 intro.mp4 --from 00:00.500 --to 00:04.500
build/bloodflow split .work/reordered.mp4 parts --every 7
build/bloodflow silence .work/reordered.mp4 speech.mp4 --preview
```

`trim` tries exact copying, then native smart cutting, then a checked FFmpeg transcode for compatible media such as SDR HEVC or variable-rate MOV. It reports which path ran. Use `cut` or `smart` to keep processing native. See the [workflow guide](docs/workflows.md) for limitations, Python and TypeScript examples.

To install locally, run `make install PREFIX="$HOME/.local"` and add `$HOME/.local/bin` to your PATH. Keep the prefix outside the checkout. Blood refuses packages containing symlinks, including the installed CLI link. Keep the installed helper files together in `libexec/bloodflow`.

### Cut between keyframes

After `make example`, try another edit with the same input. Times are integer milliseconds. Each pair includes its start and excludes its end. Choose a new output filename for every native edit.

```sh
build/bloodflow smart .work/reordered.mp4 replay.mp4 500 4500 7500 11500
ffprobe -hide_banner replay.mp4
```

### Join three clips without re-encoding

```sh
make fixtures
build/bloodflow cut .work/long.mp4 highlight.mp4 3200 6400 78400 81600 153600 156800
```

This produces a 9.6-second highlight from 160 seconds of video. The strict cutter requires independent starting frames, no reordered pictures, and complete audio and video packets. For B-frames or finer timing, choose `smart`. It can re-encode audio as well as video.

### Export twenty files

```sh
make fixtures build/split
mkdir highlights
build/split native .work/long.mp4 highlights
```

The [batch example](examples/swap/src/split.blood) calls `hflow.split(input, outputs, bounds)?` once. A failed edit stops the batch. Earlier clips remain available.

### Use it in Blood

For the original four providers, add the tagged library to an existing Blood project and commit the resulting lockfile. The new `Cutter.Auto` and `split_native` APIs require the current source checkout.

```sh
blood pkg add github:hiftikha/bloodflow@v0.1.0 --name hflow --allow-ffi \
  --allow-callback hflow_cut --allow-callback hflow_smart --caps Process
```

The package name is `hflow`. It links native code, exports two C functions, and includes providers that run external commands. Review the [manifest](package.blood) and [provider implementations](src/backends.blood) before granting those permissions.

```rust
priv fn edit(input: str, output: str) -> u8 needs { hflow.Cutter } fails { std.sys.IoError, std.Malformed } {
    let rc = hflow.Cutter.keep(input, output, [3200, 6400, 14400, 17600, 25600, 28800])?
    if rc == 1 { 0 } else { 1 }
}
```

Choose the provider where your application calls `edit`. The [complete program](examples/swap/src/main.blood) wires the host services and handles arguments.

```rust
provide { hflow.Media, std.mem.Arena, hflow.Cutter.Native } {
    edit(input, output)?
}
```

| Provider | How it runs |
|---|---|
| `Cutter.Auto` | In-process copy with smart retry, no child process (current source) |
| `Cutter.Native` | In-process packet copy with strict boundary checks |
| `Cutter.Smart` | In-process frame selection with partial re-encoding |
| `Cutter.FFmpeg` | Installed FFmpeg using a concat manifest and stream copy |
| `Cutter.Turbo` | Installed FFTurbo using fast cut and audio copy |

Use aligned ranges to compare all five. The external tools retain their own rounding and error behavior. Native errors never silently switch engines.

### Call it from C

`make` builds `build/libhflow.dylib` and `build/hflow.h`. The [CLI](native/cli.c) is a working C client. The [guide](docs/guide.md#swap-providers-in-blood) covers argument counts, return codes and the shared library.

## Benchmarks

All measurements below use synthetic clips on one Apple M3 Max. Timings include output writing and, except for session requests, process startup. Memory is peak resident memory of the process, excluding GPU memory and separate system services. The figures are medians after one excluded warm-up.

### Longer edits and repeat exports

Five timed runs per scenario after a warm-up. Times are median wall-clock measurements. The original 32-second H.264 sample forms the basis of the batch and revision tests.

| Edit | Bloodflow | Comparison | Ratio |
|---|---:|---:|---:|
| Join 100 aligned ranges from an hour-long synthetic slate | 47.9 ms | FFmpeg concat 960.7 ms | 20.1× |
| Export 100 independent clips from 320 seconds | 180.1 ms | FFmpeg multi-input seek 486.4 ms | 2.70× |
| Move one of 20 starts and re-export | 144.4 ms | Fresh Bloodflow smart edit 1,877.2 ms | 13.0× |

The hour test uses a low-bitrate color-bar video and a tone. The batch test uses two AAC tracks. Peak process memory was 14.6 MiB for Bloodflow and 239.0 MiB for FFmpeg’s seek command. The single-scan FFmpeg run used 61.0 MiB and took 6,403 ms. Each engine produced 100 clips with the expected 4,800 video packets plus 7,500 packets on each audio track.

The revision test deliberately selects twenty partial groups with packet-aligned audio. The first session export took 1,935 ms. The revision moved one start by 16 frames and reused 608 encoded frames, encoding 16. The comparison renders the **same changed edit** from scratch. A session excludes process launch and still scans the input and writes the complete output. [Method and limits](docs/workflows.md#re-export-after-an-edit) · [Commands and trials](results/workflows.json)

### 4K frame-accurate editing

For two off-keyframe ranges totaling eight seconds from a synthetic 3840×2160 H.264 clip, Bloodflow copied 183 frames and encoded 57 with VideoToolbox. Five timed runs per command, with different encoder settings. Both FFmpeg commands transcode the entire selection.

| Engine | Time | Peak process memory | Mean VMAF |
|---|---:|---:|---:|
| Bloodflow | 935.9 ms | 88.5 MiB | 98.06 |
| FFTurbo | 1,644.0 ms | 5,043.8 MiB | 96.74 |
| FFmpeg x264 | 2,097.7 ms | 2,461.7 MiB | 95.12 |
| FFmpeg VideoToolbox | 3,393.6 ms | 249.2 MiB | 95.46 |

Bloodflow ran 2.24× as fast as the quicker FFmpeg command. These results cover one edit and exclude GPU and system-service memory. [4K measurements](results/uhd.json)

### One highlight

Three aligned ranges from a 160-second 1080p MP4, with two AAC tracks. **21 timed runs per command.**

| Engine | Time | Peak memory |
|---|---:|---:|
| Bloodflow | **26.7 ms** | **11.9 MiB** |
| FFmpeg, faster stream-copy command | 49.5 ms | 27.7 MiB |
| FFTurbo | 87.0 ms | 280.4 MiB |

All three preserved 288 video packets and 450 packets on each audio track. The C control took 26.9 ms. The measurements support selective seeking and streaming. They do not establish a speed advantage for the language itself. [Other edits and controls](results/measurements.md) · [Raw trials](results/bench.json)

### Twenty outputs

Twenty separate 3.2-second clips from the same 160-second input. **Seven timed runs per command, one process per batch.**

| Engine | Time | Peak memory |
|---|---:|---:|
| Bloodflow | **64.8 ms** | **12.7 MiB** |
| FFmpeg, 20 input seeks | 74.8 ms | 45.8 MiB |
| FFmpeg, one input scan | 563.3 ms | 24.9 MiB |

All 1,920 selected video packets matched the input for each engine. The harness also checks both audio tracks and decodes each final output. [Method](docs/guide.md#batch-exports) · [Commands and trials](results/split.json)

### Frame-accurate editing

A 12-second 1080p output starting between keyframes. Bloodflow copied 312 video frames and encoded 48. **Five timed runs per command.**

| Engine | Time | Peak memory | Mean VMAF |
|---|---:|---:|---:|
| Bloodflow | **319.8 ms** | 112.5 MiB | **99.42** |
| FFTurbo | 479.6 ms | 1,331.2 MiB | 98.53 |
| FFmpeg x264 | 709.5 ms | 669.0 MiB | 97.19 |
| FFmpeg VideoToolbox | 1,411.6 ms | **105.4 MiB** | 96.66 |

VMAF compares decoded output to the selected source frames. Higher is better. The encoders use different settings. FFmpeg performs a full transcode in this comparison. [Both resolutions and methodology](results/smart.md) · [Raw trials](results/smart.json)

## Verification

```sh
brew install pkgconf davidondrej/tap/ffturbo
make test
make split-bench
make workflows-bench
make uhd-bench
make node-test  # Optional, requires Node.js
```

The tests check packet hashes, timing, frame selection, audio alignment, error handling and playback through FFmpeg and AVFoundation. The [verification guide](docs/guide.md#what-was-verified) separates Bloodflow tests from FFmpeg FATE and FFTurbo’s upstream checks, including failures and excluded targets.

## Repository

| Directory | Contents |
|---|---|
| [src](src/) | Blood edit planner, packet cursor, batch API and providers |
| [native](native/) | FFmpeg adapter, codecs, worker queues and CLI |
| [python](python/bloodflow.py) and [node](node/bloodflow.mjs) | CLI clients and TypeScript declarations |
| [examples](examples/swap/src/) | Runnable Blood programs |
| [tests](tests/) | Independent media checks, stress tests and benchmarks |
| [scripts](scripts/) | Setup, fixture generation and report tools |
| [results](results/) | Measurements, test logs and upstream coverage |
| [docs](docs/guide.md) | Integration details and limitations |

## Issues and license

[Report a bug](https://github.com/hiftikha/bloodflow/issues) with the command, macOS and FFmpeg versions, and a small reproducible input you can share.

Bloodflow is [MIT licensed](LICENSE). Bloodflow uses [Blood](https://github.com/anomalyco/blood) and links against your installed [FFmpeg](https://ffmpeg.org/). Dependencies retain their own licenses.
