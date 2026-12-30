"""Show the decision against the fastest valid FFmpeg CLI for each edit."""
from pathlib import Path
import json
from statistics import quantiles

root = Path(__file__).resolve().parents[1] / "results"
data = json.loads((root / "bench.json").read_text())
lines = [
    "# Bloodflow measurements",
    "",
    f"{data['chip']} · macOS {data['macOS']} · {data['blood']} · {data['ffturbo']}",
    "",
    data["ffmpeg"],
    "",
    "## Lossless packet copies",
    "",
    "Each cell gives median elapsed milliseconds and peak resident MiB (median of 21 fresh processes). "
    "The first run of each command is excluded. The C control uses the same container adapter. "
    "Quick FFmpeg disables stream discovery on the outer concat input.",
    "",
    "| Kept / input | Bloodflow | C control | FFTurbo | FFmpeg | Quick FFmpeg |",
    "|---|---:|---:|---:|---:|---:|",
]
gates = [
    "## Decision thresholds",
    "",
    "Ratios use median times. A pass requires ≥2× vs the faster FFmpeg command, ≥1.25× vs FFTurbo, "
    "≥25% lower peak RSS vs FFTurbo and matching packets. The interval is Bloodflow's empirical "
    "10th–90th percentile elapsed time across trials.",
    "",
    "| Kept / input | vs FFmpeg | vs FFTurbo | RSS reduction | P10–P90 (ms) | All thresholds |",
    "|---|---:|---:|---:|---:|---|",
]
for name, label in [("sparse", "9.6 / 32 s"), ("dense", "27.2 / 32 s"), ("long", "9.6 / 160 s")]:
    job = data["jobs"][name]
    m = {key: val["median"] for key, val in job.items()}
    def cell(key):
        return f"{m[key]['ms']:.1f} / {m[key]['rss']/2**20:.1f}"
    lines.append(f"| {label} | " + " | ".join(cell(k) for k in ("blood","control","turbo","ff","quick")) + " |")
    elapsed = m["blood"]["ms"]
    gain = min(m["ff"]["ms"], m["quick"]["ms"]) / elapsed
    vs_turbo = m["turbo"]["ms"] / elapsed
    savings = 1 - m["blood"]["rss"] / m["turbo"]["rss"]
    q = quantiles([s["ms"] for s in job["blood"]["samples"]], n=10, method="inclusive")
    valid = all(row["validation"] == job["blood"]["validation"] for row in job.values())
    passed = valid and gain >= 2 and vs_turbo >= 1.25 and savings >= .25
    gates.append(f"| {label} | {gain:.2f}× | {vs_turbo:.2f}× | {savings:.1%} | "
                 f"{q[0]:.1f}–{q[-1]:.1f} | {'Pass' if passed else 'Partial'} |")
lines += [""] + gates + [
    "",
    "## Upstream encoding baselines",
    "",
    "Five timed runs each. VMAF is measured on the final output after matching the YUV color tags. "
    "These settings produce different quality. These upstream runs predate the [Bloodflow smart-cut trials](smart.json).",
    "",
    "| Workload | Backend | Median ms | Peak MiB | Output MB | VMAF |",
    "|---|---|---:|---:|---:|---:|",
]
for name, label in [("scale", "4K → 1080p"), ("unaligned", "Off-keyframe cut")]:
    for key, title in [("vt", "FFmpeg VideoToolbox"), ("x264", "FFmpeg x264"), ("turbo", "FFTurbo")]:
        row = data["jobs"][name][key]
        med = row["median"]
        lines.append(f"| {label} | {title} | {med['ms']:.1f} | {med['rss']/2**20:.1f} | "
                     f"{med['size']/1e6:.2f} | {row['validation']:.2f} |")
lines += ["", "See [raw trials](bench.json) and [methodology](../README.md)."]
(root / "measurements.md").write_text("\n".join(lines) + "\n")
