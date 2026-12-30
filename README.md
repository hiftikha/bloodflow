<div align="center">

<a href="https://notfortext.com/bloodflow"><img src="docs/assets/bloodflow.svg" alt="Bloodflow" width="430"></a>

**Cut video in Blood. Keep the good parts.**

[Docs](https://notfortext.com/bloodflow) · [Install](#get-started) · [Encode and decode](docs/workflows.md#encode-and-decode) · [Examples](#examples) · [Benchmarks](#benchmarks) · [Blood](https://blood-lang.org)

</div>

> [!WARNING]
> Bloodflow is experimental and targets Apple silicon Macs. The native cutter requires indexed H.264 MP4 files. Full-file encoding and decoding support additional formats. Test your footage and playback devices before relying on it.

Bloodflow is a video library and CLI built in Blood. Encode H.264 or HEVC, inspect decoded frames, or turn three moments from an interview into a single highlight.

<a href="https://notfortext.com/bloodflow#benchmarks">
  <picture>
    <source media="(max-width: 600px)" srcset="docs/assets/benchmarks/vials-mobile.png">
    <img src="docs/assets/benchmarks/vials.png" alt="Bloodflow on synthetic H.264 video on an Apple M3 Max. It ran 20.1× as fast as FFmpeg concat joining 100 aligned ranges from color bars, 2.7× as fast as FFmpeg input seeks exporting 100 clips, and 2.24× as fast as FFmpeg x264 on one 4K edit. The batch used 94% less peak process memory than FFmpeg with input seeks.">
  </picture>
</a>

Less liquid means less time or peak process memory within each pair. [Try the interactive comparison](https://notfortext.com/bloodflow#benchmarks) · [See the commands and results](#benchmarks)

<details>
<summary>Compare with FFTurbo</summary>

<a href="https://notfortext.com/bloodflow?vs=FFTurbo#benchmarks">
  <picture>
    <source media="(max-width: 600px)" srcset="docs/assets/benchmarks/vials-ffturbo-mobile.png">
    <img src="docs/assets/benchmarks/vials-ffturbo.png" alt="On synthetic H.264 inputs, Bloodflow ran 3.26× as fast as FFTurbo for a lossless highlight, 1.5× as fast on a 1080p edit and 1.76× as fast on a 4K edit. Peak process memory was 98% lower on that 4K edit.">
  </picture>
</a>

</details>

- **Encode and decode.** Stream frames through FFmpeg’s linked libraries in one process. Use Apple VideoToolbox for hardware acceleration, or choose x264 or x265 for software encoding.
- **Lossless cuts.** Copy the original video and AAC packets when every track lines up. Bloodflow checks each range and rebuilds the timeline.
- **Frame-accurate cuts.** Start between keyframes. The smart cutter copies independently decodable sections and re-encodes the video boundaries that need it.
- **One call, five providers.** Choose automatic native routing, packet copying, smart cutting, FFmpeg or FFTurbo at the application boundary. Your edit function stays the same.
- **Batch exports.** Open the input index once for a hundred packet-aligned clips.
- **Repeat edits.** Reuse previously encoded video boundaries in an [interactive session](docs/workflows.md#re-export-after-an-edit).
- **Captions and silence.** Carry timed text through cuts and preview quiet intervals before removing them.

## Get started

On an Apple silicon Mac running macOS 15 or later with [Homebrew](https://brew.sh), install Bloodflow from the [project tap](https://github.com/hiftikha/homebrew-tap).

```sh
brew install hiftikha/tap/bloodflow
bloodflow --version
```

Homebrew installs FFmpeg and Python as dependencies. You can keep using `ffmpeg` alongside `bloodflow`. There’s no separate Blood compiler setup for CLI users.

With a local SDR video, create an H.264 MP4 using Apple’s hardware encoder and check every video frame in the result.

```sh
bloodflow encode input.mov output.mp4 --hardware --bitrate 6M
bloodflow decode output.mp4
```

For software HEVC or a file of decoded frames, try these commands. Choose a fresh filename for every output.

```sh
bloodflow encode input.mov hevc.mp4 --codec hevc --crf 24
bloodflow decode output.mp4 frames.y4m
```

`encode` and `decode` run inside Bloodflow. Ordinary `bloodflow -i …` commands still run the installed FFmpeg. See [formats, audio handling, pipes and code examples](docs/workflows.md#encode-and-decode). The benchmark charts below measure editing workloads.

### Build from source

To run the repository examples or work on the library, install the Xcode Command Line Tools and run these commands.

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

These examples use the fixture from `make example`. With Homebrew, replace `build/bloodflow` with `bloodflow` and use your own input file.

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

Add the tagged library to an existing Blood project and commit the resulting lockfile. The [codec example](examples/swap/src/codec.blood) encodes an MP4 and independently decodes it to verify the output frame count.

```sh
blood pkg add github:hiftikha/bloodflow@v0.2.0 --name hflow --allow-ffi \
  --allow-callback hflow_cut --allow-callback hflow_smart \
  --allow-callback hflow_encode --allow-callback hflow_decode --caps Process
```

The package name is `hflow`. It links native code, exports four C functions and includes providers that run external commands. Review the [manifest](package.blood) and [provider implementations](src/backends.blood) before granting those permissions.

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
| `Cutter.Auto` | In-process copy with smart retry, no child process |
| `Cutter.Native` | In-process packet copy with strict boundary checks |
| `Cutter.Smart` | In-process frame selection with partial re-encoding |
| `Cutter.FFmpeg` | Installed FFmpeg using a concat manifest and stream copy |
| `Cutter.Turbo` | Installed FFTurbo using fast cut and audio copy |

Use aligned ranges to compare all five. The external tools retain their own rounding and error behavior. Native errors never silently switch engines.

### Call it from C

Homebrew installs `include/hflow.h` and `lib/libhflow.dylib` under `$(brew --prefix bloodflow)`. A source build places both in `build/`. See the [C codec example](docs/workflows.md#call-the-library-directly), [CLI](native/cli.c) and [guide](docs/guide.md#swap-providers-in-blood).

## Benchmarks

We tested synthetic clips on one Apple M3 Max. Timings include writing the output and, except for session requests, starting the process. Peak RSS measures the process's resident memory and excludes GPU memory and separate system services. We report medians after one excluded warm-up.

Shorter bars mean less time or memory. Each chart starts at zero and scales time and memory separately. Higher VMAF scores indicate a closer match to the source frames.

### Longer edits and repeat exports

Five timed runs per scenario. The hour-long input uses low-bitrate color bars and a tone. The batch and revision tests use a synthetic 32-second H.264 sample with two AAC tracks, repeated for the 320-second batch input.

![Median export times on synthetic 1080p video. Bloodflow was 20.1× as fast as FFmpeg concat joining 100 ranges and 2.7× as fast as FFmpeg seek exporting 100 clips. A session was 13× as fast as a fresh Bloodflow render of the same revision.](docs/assets/benchmarks/workflows.svg)

<details>
<summary>Export times as a table</summary>

| Edit | Bloodflow | Comparison | Ratio |
|---|---:|---:|---:|
| Join 100 aligned ranges from an hour-long synthetic slate | 47.9 ms | FFmpeg concat 960.7 ms | 20.1× |
| Export 100 independent clips from 320 seconds | 180.1 ms | FFmpeg multi-input seek 486.4 ms | 2.70× |
| Move one of 20 starts and re-export | 144.4 ms | Fresh Bloodflow smart edit 1,877.2 ms | 13.0× |

</details>

The revision test selects 20 partial groups of pictures with packet-aligned audio. The revision moves one start by 16 frames. The session reused 608 encoded frames and encoded 16. The **13× comparison** uses a fresh Bloodflow render of the **same revised edit** as its baseline. The first session export took 1,935 ms. A revision still scans the input and writes a complete MP4. [Method and limits](docs/workflows.md#re-export-after-an-edit) · [Commands and trials](results/workflows.json)

#### Export 100 separate clips

![Batch export time and peak process memory for Bloodflow, FFmpeg with 100 input seeks and FFmpeg with one scan. Bloodflow used the least time and memory.](docs/assets/benchmarks/batch.svg)

Bloodflow used **14.6 MiB** of peak process memory, **94% less** than the faster FFmpeg command (239.0 MiB). FFmpeg's single scan used 61.0 MiB and took 6,402.8 ms. All three produced 100 clips with the expected 4,800 video packets and 7,500 packets on each audio track.

### 4K frame-accurate editing

For two off-keyframe ranges totaling eight seconds from a synthetic 3840×2160 H.264 clip, Bloodflow copied 183 frames and encoded 57 with VideoToolbox. Five timed runs per command, with different encoder settings. Both FFmpeg commands transcode the entire selection.

![4K frame-accurate cut. Bloodflow took 935.9 ms, used 88.5 MiB peak RSS and scored 98.06 VMAF.](docs/assets/benchmarks/uhd.svg)

<details>
<summary>4K results as a table</summary>

| Engine | Time | Peak process memory | Mean VMAF |
|---|---:|---:|---:|
| Bloodflow | 935.9 ms | 88.5 MiB | 98.06 |
| FFTurbo | 1,644.0 ms | 5,043.8 MiB | 96.74 |
| FFmpeg x264 | 2,097.7 ms | 2,461.7 MiB | 95.12 |
| FFmpeg VideoToolbox | 3,393.6 ms | 249.2 MiB | 95.46 |

</details>

Bloodflow ran 2.24× as fast as the quicker FFmpeg command. These results cover one edit and exclude GPU and system-service memory. [4K measurements](results/uhd.json)

### One highlight

Three aligned ranges from a 160-second 1080p MP4, with two AAC tracks. **21 timed runs per command.**

![One lossless highlight. Bloodflow took 26.7 ms, the faster FFmpeg stream-copy command took 49.5 ms and FFTurbo took 87.0 ms.](docs/assets/benchmarks/highlight.svg)

<details>
<summary>Highlight results as a table</summary>

| Engine | Time | Peak memory |
|---|---:|---:|
| Bloodflow | **26.7 ms** | **11.9 MiB** |
| FFmpeg, faster stream-copy command | 49.5 ms | 27.7 MiB |
| FFTurbo | 87.0 ms | 280.4 MiB |

</details>

All three preserved 288 video packets and 450 packets on each audio track. The C control took 26.9 ms. The measurements support selective seeking and streaming. They do not establish a speed advantage for the language itself. [Other edits and controls](results/measurements.md) · [Raw trials](results/bench.json)

### Twenty outputs

Twenty separate 3.2-second clips from the same 160-second input. **Seven timed runs per command, one process per batch.**

![Twenty separate clips. Bloodflow took 64.8 ms and used 12.7 MiB of peak process memory. FFmpeg took 74.8 ms with input seeks and 563.3 ms with one scan.](docs/assets/benchmarks/split.svg)

<details>
<summary>Twenty-clip results as a table</summary>

| Engine | Time | Peak memory |
|---|---:|---:|
| Bloodflow | **64.8 ms** | **12.7 MiB** |
| FFmpeg, 20 input seeks | 74.8 ms | 45.8 MiB |
| FFmpeg, one input scan | 563.3 ms | 24.9 MiB |

</details>

All 1,920 selected video packets matched the input for each engine. The harness also checks both audio tracks and decodes each final output. [Method](docs/guide.md#batch-exports) · [Commands and trials](results/split.json)

### Frame-accurate editing

A 12-second 1080p output starting between keyframes. Bloodflow copied 312 video frames and encoded 48. **Five timed runs per command.**

![1080p frame-accurate cut. Bloodflow had the shortest time and highest VMAF. FFmpeg VideoToolbox used the least peak process memory.](docs/assets/benchmarks/smart.svg)

<details>
<summary>1080p results as a table</summary>

| Engine | Time | Peak memory | Mean VMAF |
|---|---:|---:|---:|
| Bloodflow | **319.8 ms** | 112.5 MiB | **99.42** |
| FFTurbo | 479.6 ms | 1,331.2 MiB | 98.53 |
| FFmpeg x264 | 709.5 ms | 669.0 MiB | 97.19 |
| FFmpeg VideoToolbox | 1,411.6 ms | **105.4 MiB** | 96.66 |

</details>

The encoders use different settings. FFmpeg performs a full transcode in this comparison. [Both resolutions and methodology](results/smart.md) · [Raw trials](results/smart.json)

Run `make charts` to rebuild the [SVG graphs](docs/assets/benchmarks/) from the saved trials with Python 3. Run `make check-charts` to check that they match the [benchmark reports](results/) without running the media jobs. The [site build](site/README.md) renders the vials from the same data.

## Verification

```sh
brew install pkgconf davidondrej/tap/ffturbo
make test
make codec-test  # Just the encode and decode checks
make split-bench
make workflows-bench
make uhd-bench
make node-test  # Optional, requires Node.js
```

The tests check packet hashes, timing, frame selection, audio alignment, error handling and playback through FFmpeg and AVFoundation. The [verification guide](docs/guide.md#what-was-verified) separates Bloodflow tests from FFmpeg FATE and FFTurbo’s upstream checks, including failures and excluded targets.

## Repository

| Directory | Contents |
|---|---|
| [src](src/) | Blood codec driver, edit planner, packet cursor, batch API and providers |
| [native](native/) | FFmpeg adapter, codecs, worker queues and CLI |
| [python](python/bloodflow.py) and [node](node/bloodflow.mjs) | CLI clients and TypeScript declarations |
| [examples](examples/swap/src/) | Runnable Blood programs |
| [tests](tests/) | Independent media checks, stress tests and benchmarks |
| [scripts](scripts/) | Setup, fixture generation and report tools |
| [results](results/) | Measurements, test logs and upstream coverage |
| [docs](docs/guide.md) | Integration details and limitations |
| [site](site/README.md) | Documentation site, interactive benchmarks and social preview |

## Issues and license

[Report a bug](https://github.com/hiftikha/bloodflow/issues) with the command, macOS and FFmpeg versions, and a small reproducible input you can share.

Bloodflow is [MIT licensed](LICENSE). Bloodflow uses [Blood](https://github.com/anomalyco/blood) and links against your installed [FFmpeg](https://ffmpeg.org/). Dependencies retain their own licenses. The benchmark vials are adapted from [Spaceman for Blood](https://anoma.ly/spaceman/blood/) under the [MIT license](site/assets/Spaceman-MIT.txt).
