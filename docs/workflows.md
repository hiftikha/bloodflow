# Editing with Bloodflow

These commands use the current source build. Run `make setup` and `make example` from the checkout. The examples below assume `build` is on your PATH. The v0.1.0 tag predates the session, caption support, client libraries and automatic commands.

## Choose a cut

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

print(bf.trim("episode.mp4", "intro.mp4", [(2000, 8700)]))
print(bf.speech_ranges("episode.mp4"))
bf.every("episode.mp4", "chapters", 60000)
```

```js
import { bloodflow } from "./node/bloodflow.mjs"

const editor = bloodflow("build/bloodflow")
const ranges = await editor.speechRanges("interview.mp4")
if (ranges.length) console.log(await editor.trim("interview.mp4", "speech.mp4", ranges))
```

## Verify locally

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
