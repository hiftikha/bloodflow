"""Reproduce the 20-shot launch demo on the generated 30 fps fixture."""
from pathlib import Path
import json
import subprocess
import tempfile

from bloodflow import Session


def milliseconds(ranges):
    return [(start * 1000 // 30, end * 1000 // 30) for start, end in ranges]


def export_versions(source, directory):
    # Keep the last 32 frames of each of 20 closed groups of 48 frames.
    first = [(start + 16, start + 48) for start in range(0, 960, 48)]
    changed = first.copy()
    start, end = first[9]
    changed[9] = (start + 16, end)
    versions = [("first", first), ("changed", changed), ("restored", first)]
    stats = {}
    with Session(source) as session:
        for name, ranges in versions:
            stats[name] = session.export(directory / f"{name}.mp4", milliseconds(ranges))
    return stats


def video_packets(path):
    data = subprocess.check_output([
        "ffprobe", "-v", "error", "-select_streams", "v:0", "-show_packets",
        "-show_streams", "-show_data_hash", "sha256", "-show_entries",
        "stream=time_base:packet=pts,dts,duration,data_hash", "-of", "json", path,
    ])
    return json.loads(data)


def verify(directory):
    first = video_packets(directory / "first.mp4")
    changed = video_packets(directory / "changed.mp4")
    restored = video_packets(directory / "restored.mp4")
    if len(first["packets"]) != 640 or len(changed["packets"]) != 624:
        raise RuntimeError("Unexpected video frame count")
    # The first nine shots precede the shortened shot. The final ten follow it.
    old = [p["data_hash"] for p in first["packets"]]
    new = [p["data_hash"] for p in changed["packets"]]
    if old[:288] != new[:288] or old[320:] != new[304:]:
        raise RuntimeError("An unchanged shot has different video packets")
    if first != restored:
        raise RuntimeError("Restored video packets or timestamps differ")


if __name__ == "__main__":
    work = Path(".work")
    output = Path(tempfile.mkdtemp(prefix="revise.", dir=work))
    print(f"Saving three exports in {output}")
    for name, counts in export_versions(work / "cut.mp4", output).items():
        print(f"{name:8}  {counts['reused']:3} reused  {counts['encoded']:3} encoded")
    verify(output)
    print("Verified all 608 unchanged video packets and all 640 restored video packets.")
