"""Run complete processes, rotating order. Quality checks never count as encoding."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
from statistics import median
import time

from check import check_cut, check_encode, packets, run

ROOT = Path(__file__).resolve().parents[1]
os.chdir(ROOT / ".work")
rng = random.Random(4301)
report = ROOT / "results/bench.json"
results = {
    "chip": run("sysctl", "-n", "machdep.cpu.brand_string").strip(),
    "macOS": run("sw_vers", "-productVersion").strip(),
    "ffmpeg": run("ffmpeg", "-version").splitlines()[0],
    "ffturbo": run("ffturbo", "--version").strip(),
    "blood": run(os.environ.get("BLOOD", "../.local/blood/blood"), "--version").strip(),
    "inputs": {p: hashlib.sha256(Path(p).read_bytes()).hexdigest() for p in ("cut.mp4", "scale.mp4", "long.mp4")},
    "jobs": {},
}


def execute(command):
    with open("stdout.log", "wb") as log:
        before = time.perf_counter_ns()
        pid = os.posix_spawnp(command[0], command, os.environ,
                              file_actions=[(os.POSIX_SPAWN_DUP2, log.fileno(), 1)])
        _, status, usage = os.wait4(pid, 0)
        elapsed = (time.perf_counter_ns() - before) / 1e6
    if status:
        raise RuntimeError((command, status, Path("stdout.log").read_text()))
    row = dict(ms=round(elapsed, 3), rss=usage.ru_maxrss,
               cpu_ms=round((usage.ru_utime + usage.ru_stime) * 1000, 3))
    if command[0] == "ffturbo":
        meta = json.loads(Path("stdout.log").read_text())
        row.update(stages=meta["timings_sec"], gops=meta["gops"])
    return row


def measure(job, commands, rounds, validate):
    rows = {name: {"argv": cmd, "samples": []} for name, cmd in commands.items()}
    names = list(rows)
    for r in range(rounds + 1):
        rng.shuffle(names)
        for name in names:
            dest = Path(name + ".mp4")
            dest.unlink(missing_ok=True)
            row = execute(commands[name])
            row.update(size=dest.stat().st_size, round=r)
            if r:
                rows[name]["samples"].append(row)
            else:
                rows[name]["warmup"] = row
    for name, data in rows.items():
        dest = Path(name + ".mp4")
        data["median"] = {k: median(s[k] for s in data["samples"])
                          for k in ("ms", "rss", "cpu_ms", "size")}
        data["validation"] = validate(dest)
        print(job, name, data["median"], data["validation"], flush=True)
        dest.unlink()
    results["jobs"][job] = rows



def seconds(ms):
    return f"{ms / 1000:.3f}"


def lossless(name, keep, src, source="cut.mp4"):
    intervals = [str(x) for pair in keep for x in pair]
    manifest = "ffconcat version 1.0\n" + "".join(
        f"file {source}\ninpoint {seconds(a)}\noutpoint {seconds(b)}\n" for a, b in keep)
    Path(name + ".txt").write_text(manifest)
    trim = f"{seconds(keep[0][0])}-{seconds(keep[-1][1])}"
    remove = ",".join(f"{seconds(a[1])}-{seconds(b[0])}" for a, b in zip(keep, keep[1:]))
    commands = {
        "blood": ["../build/hflow", "cut", source, "blood.mp4", *intervals],
        "control": ["../build/control", "cut", source, "control.mp4", *intervals],
        "turbo": ["ffturbo", source, "-o", "turbo.mp4", "--trim", trim,
                  "--cut", remove, "--fast-cut", "--audio", "copy", "--json"],
        "ff": ["ffmpeg", "-v", "error", "-auto_convert", "0", "-f", "concat",
               "-i", name + ".txt", "-map", "0", "-c", "copy", "ff.mp4"],
    }
    commands["quick"] = ["ffmpeg", "-v", "error", "-nofind_stream_info",
                         "-auto_convert", "0", "-f", "concat", "-i", name + ".txt",
                         "-map", "0", "-c", "copy", "quick.mp4"]
    measure(name, commands, 21, lambda p: check_cut(src, p, keep))


def encode():
    scale = "scale=1920:1080:flags=lanczos"
    commands = {
        "vt": "ffmpeg -v error -hwaccel videotoolbox -hwaccel_output_format videotoolbox_vld -i scale.mp4 -vf scale_vt=1920:1080 -c:v h264_videotoolbox -b:v 8M -c:a copy vt.mp4".split(),
        "x264": f"ffmpeg -v error -i scale.mp4 -vf {scale} -c:v libx264 -preset veryfast -b:v 8M -c:a copy x264.mp4".split(),
        "turbo": "ffturbo scale.mp4 -o turbo.mp4 --scale 1080p --bitrate 8M --json".split(),
    }
    measure("scale", commands, 5, lambda p: check_encode(p, scale, 240, 1))

    # Trim to 0.5..15.5 seconds, excising 4.5..7.5 seconds.
    select = "lt(t,4.5)+gte(t,7.5)"
    video = f"trim=start=0.5:end=15.5,select='{select}',setpts=N/(30*TB)"
    # Use sample-exact atrim + concat for the two audio ranges.
    graph = f"[0:v]{video}[v]"
    for i in range(2):
        graph += (f";[0:a:{i}]atrim=0.5:4.5,asetpts=PTS-STARTPTS[a{i}]"
                  f";[0:a:{i}]atrim=7.5:15.5,asetpts=PTS-STARTPTS[b{i}]"
                  f";[a{i}][b{i}]concat=n=2:v=0:a=1[out{i}]")
    commands = {
        "turbo": "ffturbo cut.mp4 -o turbo.mp4 --trim 0.5-15.5 --cut 4.5-7.5 --audio aac --json".split(),
    }
    for name, codec in (("vt", ["h264_videotoolbox", "-b:v", "9M"]),
                        ("x264", ["libx264", "-preset", "veryfast", "-crf", "18"])):
        commands[name] = ["ffmpeg", "-v", "error", "-i", "cut.mp4", "-filter_complex", graph,
                          "-map", "[v]", "-map", "[out0]", "-map", "[out1]", "-c:v", *codec,
                          "-c:a", "aac", "-b:a", "128k", name + ".mp4"]
    measure("unaligned", commands, 5, lambda p: check_encode(p, video, 360, 2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--cuts-only", action="store_true",
                        help="reuse previous encode baselines for identical inputs and versions")
    args = parser.parse_args()
    if args.cuts_only:
        old = json.loads(report.read_text())
        if any(old[k] != v for k, v in results.items() if k != "jobs"):
            raise SystemExit("input or versions changed, run the full benchmark")
    src = packets("cut.mp4")
    lossless("sparse", [(3200, 6400), (14400, 17600), (25600, 28800)], src)
    lossless("dense", [(1600, 14400), (16000, 30400)], src)
    lossless("long", [(3200, 6400), (78400, 81600), (153600, 156800)],
             packets("long.mp4"), "long.mp4")
    if args.cuts_only:
        for name in ("scale", "unaligned"):
            results["jobs"][name] = old["jobs"][name]
    else:
        encode()
    report.write_text(json.dumps(results, indent=2) + "\n")
