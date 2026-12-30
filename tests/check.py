"""Independent expected packets from the source, including their exact timeline."""
from fractions import Fraction
import json
from pathlib import Path
import subprocess


def run(*args):
    return subprocess.check_output(args, text=True)


def packets(path):
    data = json.loads(run("ffprobe", "-v", "error", "-show_packets", "-show_streams",
                          "-show_data_hash", "sha256", "-of", "json", path))
    streams = data["streams"]
    tracks = [[] for _ in streams]
    for p in data["packets"]:
        i = p["stream_index"]
        unit = Fraction(streams[i]["time_base"])
        tracks[i].append((p["pts"] * unit, p["dts"] * unit, p["duration"] * unit,
                          p["data_hash"], "K" in p["flags"]))
    return streams, tracks


def decode(path, frames):
    run("ffmpeg", "-v", "error", "-xerror", "-i", path, "-map", "0", "-f", "null", "-")
    run("../build/decode", path, str(frames))


def check_cut(source, path, keep):
    src, originals = source
    streams, tracks = packets(path)
    assert len(tracks) == len(originals)
    for i, original in enumerate(originals):
        for key in ("codec_name", "extradata_hash", "width", "height", "sample_rate", "channels"):
            assert streams[i].get(key) == src[i].get(key), (path, i, key)
        expected = []
        offset = Fraction(0)
        for start, stop in keep:
            a, b = Fraction(start, 1000), Fraction(stop, 1000)
            for pts, dts, duration, digest, key in original:
                if a <= pts < b:
                    expected.append((pts - a + offset, dts - a + offset, duration, digest, key))
            offset += b - a
        assert tracks[i] == expected, (path, i, len(tracks[i]), len(expected))
        assert tracks[i][-1][0] + tracks[i][-1][2] == offset
    decode(path, len(tracks[0]))
    return [len(t) for t in tracks]


def check_encode(path, reference, frames, audio):
    streams, tracks = packets(path)
    assert [s["codec_name"] for s in streams] == ["h264"] + ["aac"] * audio
    assert (streams[0]["width"], streams[0]["height"]) == (1920, 1080)
    assert sorted(p[0] for p in tracks[0]) == [Fraction(i, 30) for i in range(frames)]
    for t in tracks[1:]:
        assert abs(t[-1][0] + t[-1][2] - Fraction(frames, 30)) <= Fraction(1024, 48000)
    decode(path, frames)
    # Compare every frame at the same timestamp, outside the timing loop.
    # testsrc2 inputs have unspecified tags. Avoid automatic RGB conversion
    # when an encoder assigns BT.709 to otherwise identical YUV samples.
    tags = "setparams=range=tv:colorspace=bt709:color_trc=bt709:color_primaries=bt709"
    graph = (f"[0:v]{tags},settb=1/30,setpts=N[dist];[1:v]{tags}," + reference +
             f",{tags},settb=1/30,setpts=N[ref];[dist][ref]libvmaf=n_threads=6:shortest=1:"
             "log_fmt=json:log_path=quality.json")
    run("ffmpeg", "-v", "error", "-xerror", "-i", path, "-i",
        "scale.mp4" if audio == 1 else "cut.mp4", "-lavfi", graph, "-an", "-f", "null", "-")
    scores = json.loads(Path("quality.json").read_text())
    assert len(scores["frames"]) == frames
    return scores["pooled_metrics"]["vmaf"]["mean"]


if __name__ == "__main__":
    import os
    import tempfile
    import resource
    import signal
    os.chdir(Path(__file__).resolve().parents[1] / ".work")
    with tempfile.TemporaryDirectory(dir=".") as tmp:
        dest = Path(tmp) / "dest.mp4"

        def cut(src, *args, ok=False, limit=False):
            def full_disk():
                signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
                resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))

            p = subprocess.run(["../build/hflow", "cut", src, dest, *map(str, args)],
                               capture_output=True, preexec_fn=full_disk if limit else None)
            assert p.returncode == (0 if ok else 1), (p.returncode, p.stderr)
            assert not list(dest.parent.glob("*.hflow.*"))

        for args in [(1, 3200), (0, 3210), (0, 33000), (0, 3200, 1600, 4800),
                     (3200, 3200), (-1, 0), (0, 1000), (800, 1600)]:
            cut("cut.mp4", *args)
            assert not dest.exists()
        cut("cut.mp4", 0, 1600, limit=True)
        cut("scale.mp4", 0, 1600)
        reordered = Path(tmp) / "reordered.mp4"
        run("ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=s=320x240:r=30:d=2",
            "-c:v", "libx264", "-bf", "3", reordered)
        cut(reordered, 0, 1600)
        damaged = Path(tmp) / "broken.mp4"
        with open("cut.mp4", "rb") as f:
            damaged.write_bytes(f.read(200000))
        cut(damaged, 0, 3200)
        assert not dest.exists()
        cut("cut.mp4", 0, 3200, 4800, 6400, ok=True)
        before = dest.read_bytes()
        cut("cut.mp4", 0, 1600)
        assert dest.read_bytes() == before
        print("verified packet counts:", check_cut(packets("cut.mp4"), dest, [(0, 3200), (4800, 6400)]))
        print("invalid intervals, unsupported media, short write, truncation, overwrite and cleanup passed")
        source = packets("cut.mp4")
        for provider in ("auto", "native", "smart", "ffmpeg", "turbo"):
            out = Path(tmp) / f"swap {provider}.mp4"
            run("../build/demo", provider, "cut.mp4", out)
            counts = check_cut(source, out, [(3200, 6400), (14400, 17600), (25600, 28800)])
            print("Blood provider", provider, "matched", counts)
        assert run("../build/hflow", "-version") == run("ffmpeg", "-version")
        assert run("../build/hflow", "turbo", "--version") == run("ffturbo", "--version")
