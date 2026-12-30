"""Compare one Blood process with two single-process FFmpeg stream-copy plans."""
import hashlib
import json
import os
from pathlib import Path
import random
from statistics import median
import subprocess
import tempfile
import time

from check import check_cut, packets, run

ROOT = Path(__file__).resolve().parents[1]
SPANS = [(1600 + i * 8000, 4800 + i * 8000) for i in range(20)]
ROUNDS = 7


def commands():
    base = ["ffmpeg", "-nostdin", "-loglevel", "error", "-nofind_stream_info"]
    scan = base + ["-i", "long.mp4"]
    seek = base[:4]
    for start, end in SPANS:
        seek += ["-nofind_stream_info", "-ss", str(start / 1000), "-t", "3.2", "-i", "long.mp4"]
    for i, (start, end) in enumerate(SPANS):
        dest = f"OUT/clip-{i}.mp4"
        scan += ["-map", "0", "-ss", str(start / 1000), "-t", "3.2", "-c", "copy", dest]
        seek += ["-map", str(i), "-c", "copy", dest]
    return {"bloodflow": ["../build/split", "native", "long.mp4", "OUT"],
            "ffmpeg_scan": scan, "ffmpeg_seek": seek}


def measure(cmd):
    t = time.monotonic_ns()
    pid = os.posix_spawnp(cmd[0], cmd, os.environ)
    _, status, usage = os.wait4(pid, 0)
    elapsed = time.monotonic_ns() - t
    if status:
        raise subprocess.CalledProcessError(status, cmd)
    return {"ms": round(elapsed / 1e6, 3), "rss": usage.ru_maxrss}


def main():
    os.chdir(ROOT / ".work")
    source = packets("long.mp4")
    commands_by_name = commands()
    report = dict(chip=run("sysctl", "-n", "machdep.cpu.brand_string").strip(),
                  macos=run("sw_vers", "-productVersion").strip(),
                  ffmpeg=run("ffmpeg", "-version").splitlines()[0],
                  blood=run(os.environ.get("BLOOD", "../.local/blood/blood"), "--version").strip(),
                  sha256=hashlib.sha256(Path("long.mp4").read_bytes()).hexdigest(), spans_ms=SPANS,
                  jobs={k: {"argv": v, "trials": []} for k, v in commands_by_name.items()})
    rng = random.Random(5113)
    order = list(commands_by_name)
    for i in range(ROUNDS + 1):
        rng.shuffle(order)
        for key in order:
            item = report["jobs"][key]
            with tempfile.TemporaryDirectory(dir=".") as tmp:
                cmd = [s.replace("OUT", tmp) for s in item["argv"]]
                trial = measure(cmd)
                assert len(list(Path(tmp).glob("*.mp4"))) == 20
                if i:
                    item["trials"].append(trial)
                else:
                    item["warmup"] = trial
                print(i, key, trial, flush=True)
                if i == ROUNDS:
                    item["validation"] = [check_cut(source, Path(tmp) / f"clip-{j}.mp4", [span])
                                          for j, span in enumerate(SPANS)]
                    assert item["validation"] == [[96, 150, 150]] * 20
                    item["median"] = {k: median(r[k] for r in item["trials"]) for k in trial}
                    print(key, item["median"], flush=True)
    (ROOT / "results/split.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
