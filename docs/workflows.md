# Encoding and editing with Bloodflow

On an Apple silicon Mac with Homebrew, run `brew install hiftikha/tap/bloodflow`. Homebrew manages the FFmpeg libraries and Python helper. Run `bloodflow --version` to check the install. For the sample files under `.work`, follow the [source instructions](../README.md#build-from-source).

## Encode and decode

Convert a local video to H.264 and verify that every frame in the new MP4 decodes. Use a fresh destination for each command.

```sh
bloodflow encode input.mov output.mp4
bloodflow decode output.mp4
```

With no output path, `decode` reads the video frames, checks presentation order and compares the frame count to the container’s count when available. It prints JSON with dimensions and counters. This checks the video stream only. It does not assess visual quality or validate audio. A source with no declared frame count can end early without a detectable error.

### Choose an encoder

```sh
bloodflow encode input.mov phone.mp4 --hardware --bitrate 6M
bloodflow encode input.mov archive.mp4 --codec hevc --crf 22 --preset medium
bloodflow encode -i input.mov -c:v libx264 -crf 18 preview.mp4
```

| Option | Effect |
|---|---|
| `--codec h264` or `--codec hevc` | Software x264 by default. Select HEVC for x265. The MP4 uses the `hvc1` tag for HEVC. |
| `--crf 0…51` | Software quality setting. The default is 20. Lower values favor quality. x264 at 0 preserves the 8-bit 4:2:0 pixels sent to it. |
| `--preset` | Choose `ultrafast`, `veryfast` (default), `fast`, `medium` or `slow` for software encoding. |
| `--bitrate 6M` | Target 6,000,000 bits per second. Accepts an integer in bits per second or a `k` or `M` suffix. Choose bitrate or CRF, never both. |
| `--hardware` | Require a VideoToolbox encoder. Omit CRF and preset. The default target is four bits per second per pixel, limited to 1–80 Mbps. |
| `--video-only` | Drop every other track, including all audio and captions. |

The [Blood driver](../src/codec.blood) drains delayed pictures, checks timestamps and counts output packets. The [native adapter](../native/codec.c) calls the linked FFmpeg libraries in the same process. `bloodflow encode` accepts a small set of familiar FFmpeg options. For filters, custom stream maps or other FFmpeg syntax, `bloodflow -i …` forwards arguments to the installed `ffmpeg` executable.

With `--hardware`, compatible 8-bit 4:2:0 H.264 and HEVC sources pass VideoToolbox pixel buffers straight to the encoder. The JSON field `hardware_frames` counts frames returned by that decoder. Other sources use software decoding before hardware encoding. For a hardware-only decode check, use `bloodflow decode input.mp4 --hardware`. Unsupported inputs fail that check.

### Export frames or use a pipe

```sh
bloodflow decode input.mp4 frames.y4m
bloodflow decode input.mp4 frames.yuv
bloodflow encode frames.y4m restored.mp4
bloodflow decode input.mp4 - | bloodflow encode - silent.mp4 --codec hevc
```

Y4M stores dimensions, pixel layout and a constant frame rate. Raw `.yuv` contains tightly packed 8-bit Y, U and V planes in presentation order, with no header or timestamps. Both formats keep the stored orientation and omit sound. For variable frame rates, encode the original directly to keep presentation times. A Y4M export refuses irregular timestamps. Use `--format raw` with `-` for raw pixels on stdout. The report goes to stderr when streaming pixels. Enable `set -o pipefail` in your shell to catch upstream failures. Bytes already sent down a pipe cannot be recalled.

### Supported media

- Use local MP4, MOV, Matroska, WebM or Y4M files with a single video track. Standard input accepts Y4M. Software decoding depends on the installed FFmpeg decoders. The tests include H.264, HEVC, ProRes and VP9.
- MP4 encoding and pixel export target progressive SDR video with even dimensions. Higher bit depths and other chroma layouts are converted to 8-bit 4:2:0. MP4 keeps the display rotation. Keep the source for HDR, chapters and other metadata.
- AAC and MP4 timed text are copied. Other decodable audio such as PCM or Opus is converted to AAC when its sample rate, layout and timestamps are supported. The converter accepts up to eight channels and requires continuous samples. Unsupported extra tracks fail the encode unless you choose `--video-only`.
- File outputs appear only after successful completion. Choose a new path on a filesystem that supports hard links. Decoded frames can be large. For a conversion with sound and timestamps, use `encode` directly.

### Call the library directly

The [Blood example](../examples/swap/src/codec.blood) calls `hflow.encode` and `hflow.decode` inside `provide { std.sys.Host, std.mem.Arena, hflow.CodecMedia }`. With the repository set up, run `make build/codec-demo` and `build/codec-demo input.mov checked.mp4`. See [package permissions](../README.md#use-it-in-blood) to add the library to another project.

Build the [C example](../examples/codec.c) from the checkout against the installed Homebrew library.

```sh
prefix="$(brew --prefix bloodflow)"
cc examples/codec.c -I"$prefix/include" -L"$prefix/lib" \
  -Wl,-rpath,"$prefix/lib" -lhflow -o codec
./codec input.mov from-c.mp4
```

In C, initialize `hflow_EncodeOptions options = {.crf = -1}` for defaults. Zero selects CRF 0. Set `codec = 1` for HEVC or `hardware = 1` for VideoToolbox. For `hflow_decode`, mode 0 takes an empty output string and checks the video, 1 writes Y4M and 2 writes raw pixels. The fourth argument selects software (0) or hardware (1) decoding. Both calls return 1 on success. Only read the statistics after success.

## Choose a cut

These examples use `.work/reordered.mp4` from `make example`. With Homebrew, substitute your own local file and skip the PATH change.

```sh
export PATH="$PWD/build:$PATH"
bloodflow trim .work/reordered.mp4 clip.mp4 --from 00:00.500 --to 00:04.500
bloodflow trim .work/reordered.mp4 reel.mp4 500 4500 7500 11500
```

Use a new MP4 destination for each edit. Clock arguments accept seconds, MM:SS or HH:MM:SS with up to three decimal places. Positional ranges are integer milliseconds. The start belongs to the selection and the end is excluded. Keep the pairs sorted and separated.

| Command | Behavior |
|---|---|
| `trim` | Try strict packet copy, then native smart cutting. If native media processing fails, try a checked FFmpeg transcode. Prints the chosen engine as JSON. |
| `cut` | Require exact stream copy. Fail on inexact cuts or unsupported streams. |
| `smart` | Require native frame selection. Print source copies, boundary encodes and hardware surfaces. |
| `split` with explicit ranges | Share one input index. Write an independent file per packet-aligned range. |
| `split --every` | Split on a clock interval. Try strict batches, then automatically trim remaining clips. |
| `silence` | Detect quiet intervals on the first audio track, keep surrounding context and trim all tracks together. |
| `revise` | Keep encoded boundaries available for later native smart edits. |

The native smart path supports compatible H.264 MP4/MOV inputs with AAC and MP4 timed text (`mov_text`). It intersects each cue with every selected interval and shifts it onto the output timeline. The strict path rejects subtitles. Keep the original for metadata, chapters and other container features. See [native constraints](guide.md#smart-cuts).

The optional FFmpeg route costs a full transcode. It handles cases such as SDR HEVC and variable-rate MOV. It requires local, zero-based, indexed media with one 8-bit 4:2:0 video stream and optional audio streams with known durations. It refuses extra streams, including subtitles, so they cannot vanish silently. It encodes H.264 with x264 and AAC, checks the selected video packet count against the output frame count, and checks the audio track count before publishing. It cannot guarantee identical timing at irregular frame boundaries. It does not preserve all metadata. Use `cut` or `smart` to disable fallback. Ordinary FFmpeg flags still invoke the installed FFmpeg directly.

## Remove pauses

```sh
bloodflow silence interview.mp4 edited.mp4 --preview
bloodflow silence interview.mp4 edited.mp4 --noise -35 --minimum 0.6 --pad 0.12
```

Preview prints the kept intervals in milliseconds without creating a file. Defaults are −35 dB, 0.6 seconds of continuous silence and 0.12 seconds of padding. The detector measures audio level. It has no knowledge of speakers or words. Check the preview before applying it to multitrack recordings, music or quiet dialogue. All-silent media produces an empty preview and refuses export.

## Export individual clips

```sh
make fixtures
mkdir highlights
bloodflow split .work/long.mp4 highlights 1600 4800 9600 12800
bloodflow split .work/reordered.mp4 chunks --every 7
```

The first command needs an existing destination directory. The second creates it if needed, includes the final partial clip and reports how many clips used each engine. Each file is called `clip-0.mp4`, `clip-1.mp4`, and so on. Adjacent ranges are valid for independent files. Publication is atomic per file. A failure leaves earlier clips in place. `--every` tries groups of up to 256 clips. Nonaligned edits can require repeated scans.

## Re-export after an edit

From the repository root run `PYTHONPATH=python python3` and try this example.

```python
from bloodflow import Session

with Session(".work/reordered.mp4") as edit:
    print(edit.export("first.mp4", [(500, 4500), (7500, 11500)]))
    print(edit.export("second.mp4", [(600, 4500), (7500, 11500)]))
```

The second edit moves the first cut by 100 milliseconds. The unchanged second boundary can be reused. Each result counts original frames copied, new frames encoded and previously encoded frames reused. Use one caller per context. Closing the context frees the cache. No media cache is written to disk.

A revision still reopens and scans the source, processes audio and subtitles again, and writes a complete new MP4. Only independently decodable encoded video boundaries are reused. Keys cover the complete source GOP, its packet timing, codec configuration and selected span. Entries are evicted by least recent use at 256 entries or 32 MiB of accounted packet data. This excludes temporary allocations, allocator overhead, source packets and codec memory. An oversize piece bypasses the cache. Expect smaller gains with few edits, long files, frequent eviction or expensive audio processing.

For another language, start `bloodflow revise INPUT` and send one UTF-8 line per edit. Separate the output path and each millisecond value by tabs. Lines are limited to 64 KiB. Read one space-delimited line with status, copies, fresh encodes and reuses. Status 1 means success, −1 means invalid ranges and −2 means a native processing error. Only use the counters on success. Close stdin to end the process.

## Call from an application

The [Python module](../python/bloodflow.py) and [Node module](../node/bloodflow.mjs) with [TypeScript declarations](../node/bloodflow.d.mts) use the CLI through argument arrays. Both work without third-party Python or Node packages. These are source modules. They are not published to package registries.

```python
import bloodflow as bf

print(bf.encode("camera.mov", "episode.mp4", hardware=True, bitrate="6M"))
print(bf.decode("episode.mp4"))
print(bf.trim("episode.mp4", "intro.mp4", [(2000, 8700)]))
print(bf.speech_ranges("episode.mp4"))
bf.every("episode.mp4", "chapters", 60000)
```

```js
import { bloodflow } from "./node/bloodflow.mjs"

const editor = bloodflow() // Finds the installed CLI on PATH.
console.log(await editor.encode("camera.mov", "interview.mp4", { crf: 18 }))
console.log(await editor.decode("interview.mp4"))
const ranges = await editor.speechRanges("interview.mp4")
if (ranges.length) console.log(await editor.trim("interview.mp4", "speech.mp4", ranges))
```

## Verify locally

Run `make codec-test` for just the codec suite. It hides executables from the native commands, checks pixel bytes against FFmpeg and compares source timestamps with both FFmpeg and Apple’s AVFoundation. To exercise a Homebrew installation, run `BLOODFLOW_BIN="$(command -v bloodflow)" make codec-test` from a configured checkout.

```sh
make test
make node-test
make workflows-bench
make uhd-bench
```

The [workflow suite](../tests/workflows.py) covers clipped subtitle cues, preview and silence padding, source replacement during an edit session, invalid intervals, overwrite protection, HEVC, VFR and partial final clips. The [benchmark](../tests/workflows_bench.py) verifies hashes and timestamps for every copied output packet and decodes the last round through FFmpeg and AVFoundation. Revisions also check decoded images and audio windows. The 100-output test may require increasing your shell's file descriptor limit for FFmpeg. Run benchmarks separately on an otherwise idle machine.

### Check your own footage

```sh
make corpus MEDIA_DIR="/path/to/footage"
python3 tests/corpus.py --verbose "/path/to/footage"
```

The [local survey](../tests/corpus.py) recursively tries two short ranges per MP4, MOV or M4V, away from both ends of the recording. It reports routes and failures, checks track types, channel counts, sample rates and selected video packet count, and decodes output video and audio. It skips symlinks. Files shorter than one second or with unsupported timing count as failures. Outputs use temporary files and are discarded. The verbose form prints filenames. Subjective quality, caption text and long-term A/V sync need separate checks. A high success rate on a small folder does not establish broad media compatibility.
