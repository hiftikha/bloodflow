"""Render smart-cut performance and quality gates without rerunning media jobs."""
import json
from pathlib import Path

root = Path(__file__).resolve().parents[1] / "results"
data = json.loads((root / "smart.json").read_text())
lines = [
    "# Frame-accurate cuts",
    "",
    f"{data['chip']}, macOS {data['macos']}. Both synthetic inputs have two AAC tracks. "
    "The 720p input contains B-frames. The 1080p input has no B-frames.",
    "",
    "| Output | Engine | Wall ms | CPU ms | Peak RSS MiB | Size MB | VMAF |",
    "|---|---|---:|---:|---:|---:|---:|",
]
comparisons = []
gates = ["| Output | Median time ≤ FFTurbo | Worst peak RSS < 128 MiB | VMAF ≥ prior Bloodflow |",
         "|---|---|---|---|"]
for source, name in [("reordered.mp4", "720p · 8 s"), ("cut.mp4", "1080p · 12 s")]:
    engines = data[source]["engines"]
    for key, label in [("hflow", "Bloodflow"), ("ffturbo", "FFTurbo"),
                       ("ffmpeg", "FFmpeg x264"), ("vt", "FFmpeg VideoToolbox")]:
        m = engines[key]["median"]
        lines.append(f"| {name} | {label} | {m['ms']:.1f} | {m['cpu_ms']:.1f} | "
                     f"{m['rss']/2**20:.1f} | {m['size']/1e6:.2f} | {m['vmaf']:.2f} |")
    a, b = (engines[k]["median"] for k in ("hflow", "ffturbo"))
    trials = engines["hflow"]["trials"]
    last = trials[-1]
    worst = max(t["rss"] for t in trials) / 2**20
    status = data[source]["gates"]
    labels = {True: "Pass", False: "Miss", None: "Different input"}
    gates.append(f"| {name} | {labels[status['faster_or_equal']]} | "
                 f"{labels[status['under_128_MiB']]} ({worst:.1f} MiB) | "
                 f"{labels[status['quality_preserved']]} |")
    comparisons.append(
        f"- {name}. The last Bloodflow output copied {last['copied']} pictures. "
        f"VideoToolbox encoded {last['surfaces']} and x264 encoded {last['encoded'] - last['surfaces']}. "
        f"Relative to FFTurbo, median peak process RSS changed by {a['rss']/b['rss']-1:+.1%}, "
        f"elapsed time by {a['ms']/b['ms']-1:+.1%} and file size by {a['size']/b['size']-1:+.1%}."
    )
lines += ["", *comparisons, "", "## Acceptance checks", "", *gates, "",
    "The quality check uses the [earlier serial build](smart-serial.json) only when the input "
    "SHA-256 matches. The memory check uses the largest peak across all five timed runs. "
    "The budget is a target for these workloads, not a process-wide cap.",
    "",
    "## Method", "",
    "Each command runs in a new process. One warm-up is excluded, followed by five rounds "
    "in seeded shuffled order. Times, peak resident memory and file sizes in the first table "
    "are medians. Process memory excludes external services and GPU memory. CPU time includes all process threads.",
    "",
    f"Bloodflow used video mode `{data['video']}` and worker limit `{data['workers']}`. "
    "It copies independent prefixes and complete groups, then encodes the remaining boundaries "
    "using x264 superfast CRF 21 or VideoToolbox. FFTurbo chooses its own smart-cut settings. "
    "FFmpeg re-encodes the full selection with either libx264 veryfast CRF 18 or hardware "
    "VideoToolbox decode and encode targeting the source bitrate. Codec settings and output sizes differ.",
    "",
    "Outside timing, the last output from each command is checked for frame timestamps, "
    "stream layout, audio duration within one packet, and decode success. Bloodflow also undergoes "
    "packet identity, decoded audio window, exact track duration and per-frame PSNR checks. "
    "VMAF is the full-frame mean against the selected decoded source frames after matching color tags. "
    "The results apply to these synthetic clips.",
    "",
    "[Raw trials and exact commands](smart.json) · [Benchmark](../tests/smart_bench.py) · [Usage](../README.md)",
]
(root / "smart.md").write_text("\n".join(lines) + "\n")
