# Frame-accurate cuts

Apple M3 Max, macOS 26.7.3. Both synthetic inputs have two AAC tracks. The 720p input contains B-frames. The 1080p input has no B-frames.

| Output | Engine | Wall ms | CPU ms | Peak RSS MiB | Size MB | VMAF |
|---|---|---:|---:|---:|---:|---:|
| 720p · 8 s | Bloodflow | 206.5 | 416.6 | 81.7 | 4.91 | 99.63 |
| 720p · 8 s | FFTurbo | 249.7 | 785.6 | 604.2 | 4.41 | 98.66 |
| 720p · 8 s | FFmpeg x264 | 276.7 | 2450.0 | 334.5 | 4.26 | 97.85 |
| 720p · 8 s | FFmpeg VideoToolbox | 709.3 | 312.7 | 75.0 | 4.67 | 96.74 |
| 1080p · 12 s | Bloodflow | 319.8 | 488.5 | 112.5 | 14.14 | 99.42 |
| 1080p · 12 s | FFTurbo | 479.6 | 1733.1 | 1331.2 | 13.24 | 98.53 |
| 1080p · 12 s | FFmpeg x264 | 709.5 | 6877.5 | 669.0 | 12.93 | 97.19 |
| 1080p · 12 s | FFmpeg VideoToolbox | 1411.6 | 481.9 | 105.4 | 14.16 | 96.66 |

- 720p · 8 s. The last Bloodflow output copied 192 pictures. VideoToolbox encoded 0 and x264 encoded 48. Relative to FFTurbo, median peak process RSS changed by -86.5%, elapsed time by -17.3% and file size by +11.3%.
- 1080p · 12 s. The last Bloodflow output copied 312 pictures. VideoToolbox encoded 33 and x264 encoded 15. Relative to FFTurbo, median peak process RSS changed by -91.5%, elapsed time by -33.3% and file size by +6.8%.

## Acceptance checks

| Output | Median time ≤ FFTurbo | Worst peak RSS < 128 MiB | VMAF ≥ prior Bloodflow |
|---|---|---|---|
| 720p · 8 s | Pass | Pass (81.9 MiB) | Pass |
| 1080p · 12 s | Pass | Pass (116.3 MiB) | Pass |

The quality check uses the [earlier serial build](smart-serial.json) only when the input SHA-256 matches. The memory check uses the largest peak across all five timed runs. The budget is a target for these workloads, not a process-wide cap.

## Method

Each command runs in a new process. One warm-up is excluded, followed by five rounds in seeded shuffled order. Times, peak resident memory and file sizes in the first table are medians. Process memory excludes external services and GPU memory. CPU time includes all process threads.

Bloodflow used video mode `auto` and worker limit `auto`. It copies independent prefixes and complete groups, then encodes the remaining boundaries using x264 superfast CRF 21 or VideoToolbox. FFTurbo chooses its own smart-cut settings. FFmpeg re-encodes the full selection with either libx264 veryfast CRF 18 or hardware VideoToolbox decode and encode targeting the source bitrate. Codec settings and output sizes differ.

Outside timing, the last output from each command is checked for frame timestamps, stream layout, audio duration within one packet, and decode success. Bloodflow also undergoes packet identity, decoded audio window, exact track duration and per-frame PSNR checks. VMAF is the full-frame mean against the selected decoded source frames after matching color tags. The results apply to these synthetic clips.

[Raw trials and exact commands](smart.json) · [Benchmark](../tests/smart_bench.py) · [Usage](../README.md)
