"""Exercise session reuse and an all-boundary workload beyond the queue window."""
import json
import os
from pathlib import Path
import tempfile

from smart import ROOT, TOOL, packets, pcm, verify
from smart_bench import measure


def stress(source, groups):
    # At 30 fps, keep one second starting six frames into each 48-frame group.
    spans = [(g + 6, g + 36) for g in range(0, groups * 48, 48)]
    times = [str(i * 1000 // 30) for span in spans for i in span]
    with tempfile.TemporaryDirectory(dir=ROOT / ".work") as tmp:
        path = Path(tmp) / source
        trial = measure([TOOL, "smart", source, str(path), *times])
        assert trial["copied"] == 0 and trial["encoded"] == groups * 30
        verify(path, source, spans, trial, packets(source)[1], [pcm(source, i) for i in range(2)])
        trial["under_128_MiB"] = trial["rss"] < 128 * 2**20
        print(f"{source} peak RSS {trial['rss'] / 2**20:.1f} MiB")
        return trial


if __name__ == "__main__":
    os.chdir(ROOT / ".work")
    data = {name: stress(name, groups) for name, groups in [("cut.mp4", 20), ("reordered.mp4", 8)]}
    (ROOT / "results/smart-stress.json").write_text(json.dumps(data, indent=2) + "\n")
    if not all(t["under_128_MiB"] for t in data.values()):
        raise SystemExit("Stress test exceeded the 128 MiB process memory target")
