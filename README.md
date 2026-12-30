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
- **One call, four providers.** Choose native copying, smart cutting, FFmpeg or FFTurbo at the application boundary. Your edit function stays the same.
- **Small batches.** Export clips one at a time. In the [20-clip test](#twenty-outputs), the native process peaked at 12.7 MiB.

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

From an existing Blood project, add the library and commit the resulting lockfile.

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
| `Cutter.Native` | In-process packet copy with strict boundary checks |
| `Cutter.Smart` | In-process frame selection with partial re-encoding |
| `Cutter.FFmpeg` | Installed FFmpeg using a concat manifest and stream copy |
| `Cutter.Turbo` | Installed FFTurbo using fast cut and audio copy |

Use aligned ranges to compare all four. The external tools retain their own rounding and error behavior. Native errors never silently switch engines.

### Call it from C

`make` builds `build/libhflow.dylib` and `build/hflow.h`. The [CLI](native/cli.c) is a working C client. The [guide](docs/guide.md#swap-providers-in-blood) covers argument counts, return codes and the shared library.

## Benchmarks

All measurements below use synthetic clips on one Apple M3 Max. Times include process startup and output writing. Memory is peak resident memory of the process, excluding GPU memory and separate system services. The figures are medians after one excluded warm-up.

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
```

The tests check packet hashes, timing, frame selection, audio alignment, error handling and playback through FFmpeg and AVFoundation. The [verification guide](docs/guide.md#what-was-verified) separates Bloodflow tests from FFmpeg FATE and FFTurbo’s upstream checks, including failures and excluded targets.

## Repository

| Directory | Contents |
|---|---|
| [src](src/) | Blood edit planner, packet cursor, batch API and providers |
| [native](native/) | FFmpeg adapter, codecs, worker queues and CLI |
| [examples](examples/swap/src/) | Runnable Blood programs |
| [tests](tests/) | Independent media checks, stress tests and benchmarks |
| [scripts](scripts/) | Setup, fixture generation and report tools |
| [results](results/) | Measurements, test logs and upstream coverage |
| [docs](docs/guide.md) | Integration details and limitations |

## Issues and license

[Report a bug](https://github.com/hiftikha/bloodflow/issues) with the command, macOS and FFmpeg versions, and a small reproducible input you can share.

Bloodflow is [MIT licensed](LICENSE). Bloodflow uses [Blood](https://github.com/anomalyco/blood) and links against your installed [FFmpeg](https://ffmpeg.org/). Dependencies retain their own licenses.
