# Bloodflow measurements

Apple M3 Max · macOS 26.7.3 · blood 0.0.27 (#fcb6d629, store vintage #b6a0044a) · ffturbo 0.2.0 (arm64 macOS)

ffmpeg version 9.1 Copyright (c) 2000-2026 the FFmpeg developers

## Lossless packet copies

Each cell gives median elapsed milliseconds and peak resident MiB (median of 21 fresh processes). The first run of each command is excluded. The C control uses the same container adapter. Quick FFmpeg disables stream discovery on the outer concat input.

| Kept / input | Bloodflow | C control | FFTurbo | FFmpeg | Quick FFmpeg |
|---|---:|---:|---:|---:|---:|
| 9.6 / 32 s | 26.2 / 11.1 | 25.4 / 10.9 | 42.6 / 88.8 | 50.5 / 24.2 | 45.8 / 28.1 |
| 27.2 / 32 s | 40.2 / 11.5 | 38.2 / 11.3 | 62.7 / 119.3 | 65.8 / 29.3 | 59.2 / 24.9 |
| 9.6 / 160 s | 26.7 / 11.9 | 26.9 / 11.6 | 87.0 / 280.4 | 54.7 / 28.5 | 49.5 / 27.7 |

## Decision thresholds

Ratios use median times. A pass requires ≥2× vs the faster FFmpeg command, ≥1.25× vs FFTurbo, ≥25% lower peak RSS vs FFTurbo and matching packets. The interval is Bloodflow's empirical 10th–90th percentile elapsed time across trials.

| Kept / input | vs FFmpeg | vs FFTurbo | RSS reduction | P10–P90 (ms) | All thresholds |
|---|---:|---:|---:|---:|---|
| 9.6 / 32 s | 1.75× | 1.63× | 87.5% | 24.5–31.5 | Partial |
| 27.2 / 32 s | 1.47× | 1.56× | 90.3% | 34.4–62.1 | Partial |
| 9.6 / 160 s | 1.85× | 3.26× | 95.7% | 25.9–30.4 | Partial |

## Upstream encoding baselines

Five timed runs each. VMAF is measured on the final output after matching the YUV color tags. These settings produce different quality. These upstream runs predate the [Bloodflow smart-cut trials](smart.json).

| Workload | Backend | Median ms | Peak MiB | Output MB | VMAF |
|---|---|---:|---:|---:|---:|
| 4K → 1080p | FFmpeg VideoToolbox | 1558.4 | 451.7 | 8.02 | 93.63 |
| 4K → 1080p | FFmpeg x264 | 1321.9 | 1192.3 | 8.11 | 97.31 |
| 4K → 1080p | FFTurbo | 1087.7 | 1638.1 | 7.80 | 99.98 |
| Off-keyframe cut | FFmpeg VideoToolbox | 1927.3 | 230.6 | 13.99 | 97.34 |
| Off-keyframe cut | FFmpeg x264 | 769.8 | 669.4 | 12.93 | 97.19 |
| Off-keyframe cut | FFTurbo | 476.7 | 1331.3 | 13.24 | 98.53 |

See [raw trials](bench.json) and [methodology](../README.md).
