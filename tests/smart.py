"""Independent packet, decoded picture, and sample checks for smart cuts."""
from array import array
from fractions import Fraction
import json
import math
import os
import resource
import signal
from pathlib import Path
import subprocess
import tempfile

from check import decode, packets, run

ROOT = Path(__file__).resolve().parents[1]
TOOL = str(ROOT / "build/hflow")
SOURCE = "reordered.mp4"


def pcm(path, track):
    samples = array("f")
    samples.frombytes(subprocess.check_output([
        "ffmpeg", "-v", "error", "-xerror", "-i", path, "-map", f"0:a:{track}",
        "-f", "f32le", "-"]))
    return samples


def quality(path, source, spans, frames, vmaf=False):
    # Frame-index selection is independent of Bloodflow's timestamp planner.
    selection = "+".join(f"between(n,{lo},{hi-1})" for lo, hi in spans)
    tags = "setparams=range=tv:colorspace=bt709:color_trc=bt709:color_primaries=bt709"
    metric = ("libvmaf=n_threads=6:log_fmt=json:log_path=score.json:shortest=1"
              if vmaf else "psnr=stats_file=score.log:shortest=1")
    graph = (f"[0:v]{tags},settb=1/30,setpts=N[out];[1:v]{tags},select='{selection}',"
             f"settb=1/30,setpts=N[ref];[out][ref]{metric}")
    # A chroma-location metadata change must not reset the filter's frame counter.
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(["ffmpeg", "-v", "error", "-xerror", "-reinit_filter", "0",
                        "-i", Path(path).resolve(), "-i", Path(source).resolve(),
                        "-lavfi", graph, "-an", "-f", "null", "-"], cwd=tmp, check=True)
        if vmaf:
            data = json.loads((Path(tmp) / "score.json").read_text())
            assert len(data["frames"]) == frames
            return data["pooled_metrics"]["vmaf"]["mean"]
        lines = (Path(tmp) / "score.log").read_text().splitlines()
        assert len(lines) == frames
        return [float(line.split("psnr_y:")[1].split()[0]) for line in lines]


def verify(path, source, spans, stats, reference, audio):
    streams, tracks = packets(path)
    idx = [i for lo, hi in spans for i in range(lo, hi)]
    assert len(tracks) == len(reference)
    assert len(tracks[0]) == len(idx)
    assert all(b[1] > a[1] for a, b in zip(tracks[0], tracks[0][1:]))
    pictures = sorted(tracks[0])
    original = sorted(reference[0])
    # A copied prefix must have exactly the requested presentation set
    # in decode order. Use sets of rational timestamps as the oracle.
    copyable = set()
    for key in range(0, len(original), 48):
        stop = key
        while stop < key + 48 and stop in idx:
            stop += 1
        wanted = {Fraction(f, 30) for f in range(key, stop)}
        if {p[0] for p in reference[0][key:stop]} == wanted:
            copyable.update(range(key, stop))
    copied = 0
    scores = quality(path, source, spans, len(idx))
    for i, n in enumerate(idx):
        assert pictures[i][0] == Fraction(i, 30)
        assert pictures[i][2] == Fraction(1, 30)
        if n in copyable:
            assert pictures[i][3] == original[n][3] and math.isinf(scores[i]), (i, n)
            copied += 1
        else:
            assert scores[i] >= 32, (i, n, scores[i])
    assert stats["copied"] == copied
    assert stats["encoded"] + stats.get("reused", 0) == len(idx) - copied
    if "surfaces" in stats:
        assert 0 <= stats["surfaces"] <= stats["encoded"]
    decode(path, len(idx))
    for t, src in enumerate(audio):
        count = len(idx) * 1600
        assert streams[t+1]["duration_ts"] == count
        decoded = pcm(path, t)
        assert len(decoded) >= count
        out = 0
        for lo, hi in spans:
            length = (hi-lo) * 1600
            # Compare multiple windows per span, skipping AAC overlap at the joins.
            if length > 3072:
                for off in (1024, length//2 - 512, length-2048):
                    x = decoded[out+off:out+off+1024]
                    y = src[lo*1600+off:lo*1600+off+1024]
                    error = sum((u-v)**2 for u,v in zip(x,y)) / sum(v*v for v in y)
                    assert error < 0.02, (path, t, lo, off, error)
            out += length
        if all(f * 1600 % 1024 == 0 for span in spans for f in span):
            wanted = [p[3] for a,b in spans for p in reference[t+1]
                      if Fraction(a,30) <= p[0] < Fraction(b,30)]
            assert [p[3] for p in tracks[t+1]] == wanted
    print(path.name, stats, "minimum luma PSNR", min(scores))


def main():
    os.chdir(ROOT / ".work")
    _, ref = packets(SOURCE)
    assert any(p[0] < q[0] for q,p in zip(ref[0], ref[0][1:])), "fixture needs reordered frames"
    audio = [pcm(SOURCE, i) for i in range(2)]
    with tempfile.TemporaryDirectory(dir=".") as tmp:
        cases = [
            ("aligned", [0, 3200, 4800, 8000], [(0,96), (144,240)]),
            ("mixed", [500, 4500, 7500, 11500], [(15,135), (225,345)]),
            ("one-frame", [1, 50], [(1,2)]),
            ("same-gop", [1, 50, 150, 550, 650, 840], [(1,2), (5,17), (20,26)]),
            ("prefix-and-gap", [0, 1, 500, 800], [(0,1), (15,24)]),
            ("last", [11999, 12800], [(360,384)]),
            ("merged", [0, 499, 500, 1600], [(0,48)]),
        ]
        # A future reference outside the requested span prevents a direct copy.
        unsafe = next(i for i in range(2, 48)
                      if {p[0] for p in ref[0][:i]} != {Fraction(f,30) for f in range(i)})
        cases.append(("dependent", [0, unsafe*1000//30], [(0, unsafe)]))
        # More pieces than queue slots, including repeated starts in each GOP.
        spans = [(g+k, g+k+6) for g in range(0,384,48) for k in (2, 30)]
        cases.append(("many", [f*1000//30 for span in spans for f in span], spans))
        for name, times, spans in cases:
            out = Path(tmp) / (name + ".mp4")
            stats = json.loads(run(TOOL, "smart", SOURCE, out, *map(str, times)))
            verify(out, SOURCE, spans, stats, ref, audio)
        # Keep the all-hardware path independently testable even on x264 hosts.
        for workers in ("1", "2"):
            target = Path(tmp) / f"hardware-{workers}.mp4"
            env = dict(os.environ, HFLOW_VIDEO="vt", HFLOW_WORKERS=workers)
            times, spans = cases[1][1:]
            stats = json.loads(subprocess.check_output(
                [TOOL, "smart", SOURCE, target, *map(str, times)], env=env))
            assert stats["surfaces"] == stats["encoded"] > 0
            verify(target, SOURCE, spans, stats, ref, audio)
        rejected = Path(tmp) / "invalid.mp4"

        def short_write():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (4096,4096))

        p = subprocess.run([TOOL, "smart", SOURCE, rejected, "500", "4500", "7500", "11500"],
                           capture_output=True, preexec_fn=short_write, timeout=20)
        assert p.returncode == 1 and not rejected.exists()

        # A gap on a single AAC track fails on its serial worker. The session
        # must join both codecs and discard the unpublished file on this path.
        gap = Path(tmp) / "gap.mp4"
        run("ffmpeg", "-v", "error", "-i", SOURCE, "-map", "0", "-c", "copy", "-bsf:a:0",
            r"setts=pts=PTS+gte(N\,90)*1024:dts=DTS+gte(N\,90)*1024", gap)
        p = subprocess.run([TOOL, "smart", gap, rejected, "500", "4500", "7500", "11500"],
                           capture_output=True, timeout=20)
        assert p.returncode == 1 and not rejected.exists()
        assert not list(Path(tmp).glob("*.hflow.*"))
        print("parallel short write and AAC discontinuity cleanup passed")

        for bounds in ([1,2], [0,13000], [0,500,400,900], [-1,100]):
            p = subprocess.run([TOOL,"smart",SOURCE,rejected,*map(str,bounds)], capture_output=True)
            assert p.returncode == 1 and not rejected.exists()
        # No audio, fractional frame rate. Check that 1 s starts at frame
        # 30 and 2 s excludes frame 60 on a 30000/1001 grid.
        ntsc = Path(tmp) / "ntsc.mp4"
        run("ffmpeg", "-v", "error", "-f", "lavfi", "-i",
            "testsrc2=s=640x360:r=30000/1001:d=3", "-c:v", "libx264", "-g", "30",
            "-sc_threshold", "0", "-bf", "3", ntsc)
        fractional = Path(tmp) / "fractional.mp4"
        result = json.loads(run(TOOL, "smart", ntsc, fractional, "1000", "2000"))
        assert result == {"copied": 30, "encoded": 0, "surfaces": 0}
        _, tracks = packets(fractional)
        assert sorted(p[0] for p in tracks[0]) == [Fraction(i*1001,30000) for i in range(30)]
        run("ffmpeg", "-v", "error", "-xerror", "-i", fractional, "-f", "null", "-")

        # A non-IDR recovery point cannot be transported as an independent GOP.
        opened = Path(tmp) / "open.mp4"
        run("ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=s=640x360:r=30:d=4",
            "-c:v", "libx264", "-x264-params", "open-gop=1:keyint=30:scenecut=0:bframes=3", opened)
        p = subprocess.run([TOOL,"smart",opened,rejected,"0","3000"], capture_output=True)
        assert p.returncode == 1 and not rejected.exists()
        print("fractional-rate video, invalid ranges and open GOP rejection passed")
        original = out.read_bytes()
        p = subprocess.run([TOOL,"smart",SOURCE,out,"100","800"], capture_output=True)
        assert p.returncode == 1 and out.read_bytes() == original
        assert not list(Path(tmp).glob("*.hflow.*"))


if __name__ == "__main__":
    main()
