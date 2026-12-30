"""Local compatibility survey. Outputs and logs stay in a private temporary directory."""
import argparse
from collections import Counter
from fractions import Fraction
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "python"))
import bloodflow as bf


def trial(source, output):
    streams = bf.probe(source)
    video, audio = bf.layout(streams)
    # Small off-keyframe selections near both ends. No operator-selected
    # exclusions. Unsupported durations/streams count against coverage.
    length = math.floor(bf.milliseconds(video))
    if length < 1000:
        raise ValueError("shorter than one second")
    span = min(2000, length // 4)
    ranges = [(137, 137+span), (length-137-span, length-137)]
    times = bf.bounds(ranges)
    p = subprocess.run([ROOT/"build/bloodflow", "trim", source, output, *times],
                       capture_output=True, timeout=180)
    if p.returncode:
        raise ValueError("export failed")
    engine = json.loads(p.stdout)["engine"]
    result = bf.probe(output)
    out, tracks = bf.layout(result)
    if Counter(s["codec_type"] for s in streams) != Counter(s["codec_type"] for s in result):
        raise ValueError("track mismatch")
    if [(s.get("channels"), s.get("sample_rate")) for s in audio] != [
            (s.get("channels"), s.get("sample_rate")) for s in tracks]:
        raise ValueError("audio layout changed")
    step = Fraction(video["time_base"]) * 1000
    count = 0
    with subprocess.Popen(["ffprobe", "-v", "error", "-protocol_whitelist", "file",
                           "-select_streams", "v:0", "-show_entries", "packet=pts",
                           "-of", "csv=p=0", source], text=True, stdout=subprocess.PIPE) as scan:
        for line in scan.stdout:
            text = line.partition(",")[0].strip()
            if text:
                pts = int(text) * step
                count += any(a <= pts < b for a,b in ranges)
    if scan.returncode or not count or int(out["nb_frames"]) != count:
        raise ValueError("frame count mismatch")
    subprocess.run(["ffmpeg", "-xerror", "-v", "error", "-nostdin", "-i", output,
                    "-map", "0:v", "-map", "0:a?", "-f", "null", "-"], check=True,
                   timeout=180, stderr=subprocess.DEVNULL)
    return engine


def main():
    p = argparse.ArgumentParser()
    p.add_argument("folder", type=Path)
    p.add_argument("--verbose", action="store_true", help="Include local filenames in console output")
    args = p.parse_args()
    if not args.folder.is_dir():
        p.error("expected a media directory")
    results, failures = Counter(), Counter()
    files = sorted(s for s in args.folder.resolve().rglob("*")
                   if s.is_file() and not s.is_symlink() and s.suffix.lower() in {".mp4",".mov",".m4v"})
    if not files:
        p.error("no local MP4, MOV or M4V files found")
    for source in files:
        with tempfile.TemporaryDirectory() as tmp:
            try:
                key = trial(source, Path(tmp)/"edit.mp4")
                results[key] += 1
            except (ValueError, KeyError, OSError, subprocess.SubprocessError, ArithmeticError) as exc:
                key = str(exc) if type(exc) is ValueError and len(str(exc)) < 50 else type(exc).__name__
                failures[key] += 1
            if args.verbose:
                print(source.name, key, file=sys.stderr)
    total = len(files)
    ok = sum(results.values())
    print(json.dumps(dict(files=total, passed=ok, routes=results, failures=failures,
                          percent=round(100*ok/total, 2)), indent=2))
    return int(ok < total)


if __name__ == "__main__":
    sys.exit(main())
