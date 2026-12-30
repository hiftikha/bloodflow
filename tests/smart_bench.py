"""Benchmark frame-exact boundary edits, measuring quality after the timed runs."""
from fractions import Fraction
import hashlib
import json
import os
from pathlib import Path
import random
from statistics import median
import subprocess
import sys
import tempfile
import time

from check import packets, decode, run
from smart import pcm, quality, verify, ROOT, TOOL

rng = random.Random(713)


def measure(args):
    with tempfile.TemporaryFile() as log:
        start = time.perf_counter_ns()
        pid = os.posix_spawnp(args[0], args, os.environ,
                              file_actions=[(os.POSIX_SPAWN_DUP2, log.fileno(), 1)])
        _, code, usage = os.wait4(pid, 0)
        ms = (time.perf_counter_ns() - start) / 1e6
        if code:
            raise subprocess.CalledProcessError(code, args)
        row = dict(ms=round(ms, 3), rss=usage.ru_maxrss,
                   cpu_ms=round((usage.ru_utime + usage.ru_stime) * 1000, 3))
        log.seek(0)
        if args[0] == TOOL:
            row.update(json.load(log))
        elif args[0] == "ffturbo":
            row["gops"] = json.load(log)["gops"]
        return row


def benchmark(source, end):
    spans = [(15, 135), (225, int(end * 30))]
    total = sum(b-a for a,b in spans)
    graph = (f"[0:v]trim=start=0.5:end={end},select='lt(t,4.5)+gte(t,7.5)',"
             "setpts=N/(30*TB)[v]")
    for i in range(2):
        graph += (f";[0:a:{i}]atrim=0.5:4.5,asetpts=PTS-STARTPTS[a{i}]"
                  f";[0:a:{i}]atrim=7.5:{end},asetpts=PTS-STARTPTS[b{i}]"
                  f";[a{i}][b{i}]concat=n=2:v=0:a=1[out{i}]")
    commands = {
        "hflow": [TOOL, "smart", source, "smart-hflow.mp4", "500", "4500", "7500", str(int(end*1000))],
        "ffturbo": ["ffturbo", source, "-o", "smart-ffturbo.mp4", "--trim", f"0.5-{end}",
                    "--cut", "4.5-7.5", "--audio", "aac", "--json"],
    }
    # Give the full transcode access to the same hardware and source bitrate
    # target as the VideoToolbox encoder used for partial groups in Bloodflow.
    rate = int(run("ffprobe", "-v", "error", "-select_streams", "v:0",
                   "-show_entries", "stream=bit_rate", "-of", "csv=p=0", source))
    for name, hw, codec in [
        ("ffmpeg", [], ["libx264", "-preset", "veryfast", "-crf", "18"]),
        ("vt", ["-hwaccel", "videotoolbox", "-hwaccel_output_format", "videotoolbox_vld"],
         ["h264_videotoolbox", "-bf", "0", "-b:v", str(max(2000000, min(rate, 40000000)))]),
    ]:
        commands[name] = ["ffmpeg", "-v", "error", *hw, "-i", source, "-filter_complex", graph,
                          "-map", "[v]", "-map", "[out0]", "-map", "[out1]", "-c:v", *codec,
                          "-c:a", "aac", "-b:a", "128k", f"smart-{name}.mp4"]
    rows = {k: {"trials": [], "command": ["build/hflow", *cmd[1:]] if k == "hflow" else cmd}
            for k, cmd in commands.items()}
    names = list(commands)
    for trial in range(6):
        rng.shuffle(names)
        for k in names:
            path = Path(f"smart-{k}.mp4")
            path.unlink(missing_ok=True)
            record = measure(commands[k])
            record.update(size=path.stat().st_size)
            if trial:
                rows[k]["trials"].append(record)
            else:
                rows[k]["warmup"] = record
    for k, row in rows.items():
        path = Path(f"smart-{k}.mp4")
        streams, tracks = packets(path)
        assert [s["codec_name"] for s in streams] == ["h264", "aac", "aac"]
        assert sorted(p[0] for p in tracks[0]) == [Fraction(i, 30) for i in range(total)]
        for t in tracks[1:]:
            assert abs(t[-1][0] + t[-1][2] - Fraction(total,30)) <= Fraction(1024,48000)
        if k == "hflow":
            stats = {key: row["trials"][-1][key] for key in ("copied", "encoded", "surfaces")}
            verify(path, source, spans, stats, packets(source)[1], [pcm(source, i) for i in range(2)])
        else:
            decode(path, total)
        summary = {key: median(v[key] for v in row["trials"])
                   for key in ("ms", "rss", "cpu_ms", "size")}
        summary["vmaf"] = quality(path, source, spans, total, vmaf=True)
        row["median"] = summary
        print(source, k, summary, flush=True)
        path.unlink()
    digest = hashlib.sha256(Path(source).read_bytes()).hexdigest()
    if source == "uhd.mp4":
        fast = min(rows[k]["median"]["ms"] for k in ("ffmpeg", "vt"))
        speedup = fast / rows["hflow"]["median"]["ms"]
        return dict(source_sha256=digest, frames=total, engines=rows,
                    vs_fastest_ffmpeg=speedup, reached_3x=speedup >= 3)
    baseline = json.loads((ROOT / "results/smart-serial.json").read_text())[source]
    engine = rows["hflow"]
    worst = max(x["rss"] for x in engine["trials"])
    gates = dict(
        faster_or_equal=engine["median"]["ms"] <= rows["ffturbo"]["median"]["ms"],
        under_128_MiB=worst < 128 * 2**20,
        quality_preserved=(engine["median"]["vmaf"] >= baseline["engines"]["hflow"]["median"]["vmaf"]
                           if digest == baseline["source_sha256"] else None),
    )
    print(source, gates, flush=True)
    return dict(source_sha256=digest, frames=total, engines=rows, gates=gates)


if __name__ == "__main__":
    os.chdir(ROOT / ".work")
    data = dict(video=os.environ.get("HFLOW_VIDEO", "auto"),
                workers=os.environ.get("HFLOW_WORKERS", "auto"),
                chip=run("sysctl", "-n", "machdep.cpu.brand_string").strip(),
                macos=run("sw_vers", "-productVersion").strip(),
                ffmpeg=run("ffmpeg", "-version").splitlines()[0],
                ffturbo=run("ffturbo", "--version").strip(),
                blood=run(os.environ.get("BLOOD", "../.local/blood/blood"), "--version").strip())
    uhd = sys.argv[1:] == ["--uhd"]
    jobs = [("uhd.mp4", 11.5)] if uhd else [("reordered.mp4", 11.5), ("cut.mp4", 15.5)]
    for name, end in jobs:
        data[name] = benchmark(name, end)
    target = "uhd.json" if uhd else "smart.json"
    (ROOT / "results" / target).write_text(json.dumps(data, indent=2) + "\n")
