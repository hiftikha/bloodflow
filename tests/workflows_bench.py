"""End-to-end timings with separate verification. Run via make workflows-bench."""
from fractions import Fraction
from itertools import chain
from pathlib import Path
from statistics import median
import json
import os
import random
import subprocess
import sys
import tempfile
import time

from check import packets, run, decode
from smart import pcm, verify
from split_bench import measure, ROOT

sys.path.insert(0, str(ROOT / "python"))
from bloodflow import Session

TOOL = "../build/bloodflow"
ROUNDS = 5


def record(report):
    (ROOT / "results/workflows.json").write_text(json.dumps(report, indent=2) + "\n")


def timed(commands, verify_job):
    rng = random.Random(2349)
    rows = {name: dict(argv=cmd, trials=[]) for name, cmd in commands.items()}
    for i in range(ROUNDS + 1):
        order = list(rows)
        rng.shuffle(order)
        for name in order:
            with tempfile.TemporaryDirectory(dir=".") as tmp:
                row = rows[name]
                cmd = [part.replace("OUT", tmp) for part in row["argv"]]
                result = measure(cmd)
                if i:
                    row["trials"].append(result)
                else:
                    row["warmup"] = result
                if i == ROUNDS:
                    row["median"] = {k: median(v[k] for v in row["trials"]) for k in result}
                    print(name, row["median"], flush=True)
                    row["verified"] = verify_job(Path(tmp))
    return rows


def source_index(src):
    # ffprobe JSON for the full hour is large. Stream the packet records.
    streams = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-of", "json", src))["streams"]
    scales = [Fraction(s["time_base"]) for s in streams]
    tracks = [{} for s in streams]
    with subprocess.Popen(["ffprobe", "-v", "error", "-show_packets", "-show_data_hash", "sha256",
                           "-show_entries", "packet=stream_index,pts,duration,data_hash", "-of",
                           "compact=p=0", src], stdout=subprocess.PIPE, text=True) as job:
        for line in job.stdout:
            fields = dict(p.split("=", 1) for p in line.strip().split("|") if "=" in p)
            if "stream_index" in fields:
                track = int(fields["stream_index"])
                pts = int(fields["pts"])
                duration = int(fields["duration"])
            if "data_hash" in fields and pts >= 0:
                tracks[track][pts] = (duration, fields["data_hash"])
    assert not job.returncode
    return list(zip(scales, tracks))


def packet_check(index, dest, spans):
    _, tracks = packets(dest)
    assert len(tracks) == len(index)
    for track, (scale, ref) in zip(tracks, index):
        i = 0
        elapsed = Fraction(0)
        for a, b in spans:
            pos = Fraction(a, 1000) / scale
            stop = Fraction(b, 1000) / scale
            while pos < stop:
                duration, digest = ref[pos]
                assert track[i][:4] == (elapsed, elapsed, duration * scale, digest)
                elapsed += duration * scale
                i += 1
                pos += duration
            assert pos == stop
        assert i == len(track)
    decode(dest, len(tracks[0]))
    return [len(t) for t in tracks]


def hour():
    spans = [(i * 35200 + 1600, i * 35200 + 3200) for i in range(100)]
    index = source_index("hour.mp4")
    Path("hour.ffconcat").write_text("ffconcat version 1.0\n" + "".join(
        f"file hour.mp4\ninpoint {a/1000}\noutpoint {b/1000}\n" for a, b in spans))
    commands = {"bloodflow": [TOOL, "cut", "hour.mp4", "OUT/highlight.mp4", *map(str, chain(*spans))],
                "ffmpeg_concat": ["ffmpeg", "-v", "error", "-nostdin", "-nofind_stream_info",
                                  "-auto_convert", "0", "-f", "concat", "-i", "hour.ffconcat", "-map", "0",
                                  "-c", "copy", "OUT/highlight.mp4"]}
    def verify_hour(tmp):
        return packet_check(index, tmp / "highlight.mp4", spans)
    return dict(spans=spans, jobs=timed(commands, verify_hour))


def batch():
    spans = [(i * 3200, i * 3200 + 1600) for i in range(100)]
    src = "batch.mp4"
    index = source_index(src)
    base = ["ffmpeg", "-nostdin", "-v", "error"]
    scan = base + ["-nofind_stream_info", "-i", src]
    seek = base.copy()
    for a, b in spans:
        seek.extend(["-nofind_stream_info", "-ss", str(a/1000), "-t", "1.6", "-i", src])
    for i, (a, b) in enumerate(spans):
        dest = f"OUT/clip-{i}.mp4"
        seek.extend(["-map", str(i), "-c", "copy", dest])
        scan.extend(["-map", "0", "-ss", str(a/1000), "-t", "1.6", "-c", "copy", dest])
    commands = {"bloodflow": [TOOL, "split", src, "OUT", *map(str, chain(*spans))],
                "ffmpeg_seek": seek, "ffmpeg_scan": scan}
    def verify_batch(tmp):
        assert len(list(tmp.glob("*.mp4"))) == len(spans)
        totals = [0] * len(index)
        for i, span in enumerate(spans):
            counts = packet_check(index, tmp / f"clip-{i}.mp4", [span])
            totals = [a+b for a,b in zip(totals, counts)]
        return totals
    return dict(spans=spans, jobs=timed(commands, verify_batch))


def revisions():
    source = "cut.mp4"
    spans = [(i*48+16, i*48+48) for i in range(20)]
    changed = spans.copy()
    changed[9] = (9*48+32, 9*48+48)
    plans = {"first": spans, "changed": changed, "fresh_changed": changed}
    rows = {k: dict(frames=v, trials=[]) for k, v in plans.items()}
    for i in range(ROUNDS+1):
        with tempfile.TemporaryDirectory(dir=".") as tmp:
            with Session(source) as editor:
                for name, ranges in plans.items():
                    dest = Path(tmp) / f"{name}.mp4"
                    ms = [(a*1000//30, b*1000//30) for a,b in ranges]
                    started = time.monotonic_ns()
                    if name == "fresh_changed":
                        stats = json.loads(run(TOOL, "smart", source, dest, *map(str, chain(*ms))))
                    else:
                        stats = editor.export(dest, ms)
                    stats["ms"] = round((time.monotonic_ns()-started)/1e6, 3)
                    if i:
                        rows[name]["trials"].append(stats)
                    else:
                        rows[name]["warmup"] = stats
                    if name == "changed":
                        assert stats["reused"] == 608 and stats["encoded"] == 16
            if i == ROUNDS:
                ref = packets(source)[1]
                audio = [pcm(source, t) for t in range(2)]
                for name, row in rows.items():
                    last = row["trials"][-1]
                    row["median_ms"] = median(v["ms"] for v in row["trials"])
                    print(name, row["median_ms"], flush=True)
                    verify(Path(tmp)/f"{name}.mp4", source, plans[name],
                           last, ref, audio)
    return rows


if __name__ == "__main__":
    os.chdir(ROOT / ".work")
    report = dict(chip=run("sysctl", "-n", "machdep.cpu.brand_string").strip(),
                  ffmpeg=run("ffmpeg", "-version").splitlines()[0],
                  os=run("sw_vers", "-productVersion").strip(), rounds=ROUNDS)
    for key, fn in [("revisions", revisions), ("hour", hour), ("batch", batch)]:
        report[key] = fn()
        record(report)
