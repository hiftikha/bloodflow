"""End-to-end full-file codec tests. Hide all executables from the native path."""
from fractions import Fraction
import json
import os
from pathlib import Path
import re
import resource
import signal
import subprocess
import tempfile

from check import packets, run

ROOT = Path(__file__).resolve().parents[1]
TOOL = Path(os.environ.get("BLOODFLOW_BIN", ROOT / "build/bloodflow")).absolute()
APPLE = ROOT / "build/decode"
FF = ["ffmpeg", "-v", "error", "-xerror", "-nostdin"]
PROBE = ["ffprobe", "-v", "error"]


def native(*args, data=None, fail=False, limit=False):
    def full_disk():
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))

    p = subprocess.run([TOOL, *args], input=data, capture_output=True, timeout=45,
                       env={**os.environ, "PATH": "/nonexistent"},
                       preexec_fn=full_disk if limit else None)
    if fail:
        assert p.returncode in (1, 2) and p.stderr and not p.stdout, (args, p.returncode, p.stderr[:500])
        assert not list(Path().glob("*.hflow.*"))
        return
    assert p.returncode == 0, (args, p.returncode, p.stderr[:500])
    if len(args) >= 3 and args[2] == "-":
        return p.stdout
    return json.loads(p.stdout)


def pixels(path):
    return subprocess.check_output([*FF, "-noautorotate", "-i", path, "-map", "0:v",
                                    "-pix_fmt", "yuv420p", "-fps_mode", "passthrough",
                                    "-f", "rawvideo", "-"])


def times(path):
    probe = json.loads(run(*PROBE, "-select_streams", "v:0", "-show_frames",
                           "-show_entries", "stream=time_base:frame=pts", "-of", "json", path))
    base = Fraction(probe["streams"][0]["time_base"])
    return [base * f["pts"] for f in probe["frames"]]


def playback(source, output):
    expected = times(source)
    measured = times(output)
    assert expected == measured, (source, expected[:6], measured[:6])
    apple = list(map(Fraction, run(APPLE, output, "--timestamps").splitlines()))
    assert expected == apple, (source, expected[:6], apple[:6])
    run(*FF, "-i", output, "-map", "0:v", "-map", "0:a?", "-f", "null", "-")


def roundtrip(src):
    reference = pixels(src)
    assert len(reference) == 33 * 320 * 180 * 3 // 2
    for hardware in [False, True]:
        args = ["--hardware"] if hardware else []
        report = native("decode", src, *args)
        assert report["decoded"] == 33 and report["encoded"] == 0
        assert report["hardware_frames"] == (33 if hardware else 0)
        raw = f"{hardware}.yuv"
        assert native("decode", src, raw, *args)["output"] == "yuv420p"
        assert Path(raw).read_bytes() == reference
        y4m = native("decode", src, "-", *args)
        assert y4m.startswith(b"YUV4MPEG2 W320 H180 F30:1 ")
        target = f"pipe-{hardware}.mp4"
        assert native("encode", "-", target, "--crf", "0", data=y4m)["encoded"] == 33
        assert pixels(target) == reference
        playback(src, target)
    Path("short.y4m").write_bytes(y4m[:-1])
    native("encode", "-", "short.mp4", data=y4m[:-1], fail=True)
    native("encode", "short.y4m", "short.mp4", fail=True)
    assert not Path("short.mp4").exists()
    assert native("decode", src, "-", "--format", "raw") == reference
    print("Software and hardware decode, Y4M pipes, exact lossless pixels and truncated input passed")


def encoders(src):
    original = packets(src)[1]
    for codec in ["libx264", "libx265", "h264_videotoolbox", "hevc_videotoolbox"]:
        name = "h264" if "264" in codec else "hevc"
        hardware = "videotoolbox" in codec
        dst = f"{codec} – test.mp4"
        args = ["--bitrate", "2M"] if hardware else ["--crf", "18", "--preset", "fast"]
        result = native("encode", "-i", src, "-c:v", codec, *args, dst)
        assert result["decoded"] == result["encoded"] == 33 and result["output"] == codec
        assert result["hardware_frames"] == (33 if hardware else 0)
        assert result["audio_tracks"] == 2
        streams, tracks = packets(dst)
        assert [s["codec_name"] for s in streams] == [name, "aac", "aac"]
        assert streams[2]["tags"]["language"] == "fra"
        assert original[1:] == tracks[1:], codec
        assert native("decode", dst, "--hardware")["hardware_frames"] == 33
        playback(src, dst)
    native("encode", src, "exact.mp4", "--crf", "0")
    assert pixels(src) == pixels("exact.mp4")
    print("All four encoders preserved display times and two AAC tracks, checked with FFmpeg and AVFoundation")


def formats(src):
    run(*FF, "-i", src, "-c:v", "prores_ks", "-pix_fmt", "yuv422p10le",
        "-c:a", "pcm_s16le", "camera.mov")
    run(*FF, "-i", src, "-c:v", "libvpx-vp9", "-c:a", "libopus", "browser.webm")
    for item in ["camera.mov", "browser.webm"]:
        out = item + ".mp4"
        assert native("encode", item, out)["audio_tracks"] == 1
        streams, _ = packets(out)
        assert [s["codec_name"] for s in streams] == ["h264", "aac"]
        assert streams[0]["duration"] == streams[1]["duration"] == "1.100000"
        pcm = subprocess.check_output([*FF, "-i", out, "-map", "0:a:0", "-f", "s16le", "-"])
        assert abs(len(pcm) // 2 - 52800) < 1024 and any(pcm)
        playback(item, out)
    run(*FF, "-i", src, "-map", "0:a:0", "-map", "0:v", "-c", "copy", "audio-first.mp4")
    native("encode", "audio-first.mp4", "mapped.mp4", "--video-only")
    assert len(packets("mapped.mp4")[0]) == 1
    playback(src, "mapped.mp4")
    run(*FF, "-f", "lavfi", "-i", "testsrc2=s=320x180:r=30:d=3", "-vf",
        "select='lt(t,1)+gte(t,2)+not(mod(n,2))'", "-fps_mode", "vfr", "-c:v", "libx264", "vfr.mp4")
    for label, args in [("cpu", []), ("vt", ["--hardware"])]:
        out = f"vfr-{label}.mp4"
        assert native("encode", "vfr.mp4", out, *args)["encoded"] == 75
        playback("vfr.mp4", out)
    native("decode", "vfr.mp4", "variable.y4m", fail=True)
    assert not Path("variable.y4m").exists()
    run(*FF, "-f", "lavfi", "-i", "testsrc2=s=320x180:r=30000/1001:d=1", "-c:v", "libx264", "film.mp4")
    native("decode", "film.mp4", "film.y4m")
    native("encode", "film.y4m", "film-out.mp4")
    playback("film.mp4", "film-out.mp4")
    print("ProRes/PCM, VP9/Opus, audio-first, 30000/1001 and variable frame rates passed")


def metadata(src):
    Path("text.srt").write_text("1\n00:00:00,000 --> 00:00:00,500\nTitle\n")
    run(*FF, "-display_rotation:v:0", "90", "-i", src, "-i", "text.srt", "-map", "0", "-map",
        "1:s", "-c", "copy", "-c:s", "mov_text", "-metadata:s:s:0", "language=eng", "phone.mp4")
    assert native("encode", "phone.mp4", "kept.mp4")["subtitle_tracks"] == 1
    info = json.loads(run(*PROBE, "-of", "json", "-show_streams", "kept.mp4"))["streams"]
    assert any(s.get("rotation") == 90 for s in info[0]["side_data_list"])
    assert info[3]["tags"]["language"] == "eng"
    assert "Title" in run(*FF, "-i", "kept.mp4", "-map", "0:s", "-f", "srt", "-")
    run(*FF, "-i", src, "-i", "text.srt", "-map", "0", "-map", "1:s", "-c", "copy", "extra.mkv")
    native("encode", "extra.mkv", "dropped.mp4", fail=True)
    assert not Path("dropped.mp4").exists()
    print("Rotation, language tags, MP4 captions and rejection of unsupported tracks passed")


def failures(src):
    for args in (["--crf", "52"], ["--bitrate", "0"], ["--hardware", "--crf", "22"],
                 ["--bitrate", "6M", "--crf", "24"], ["--codec", "bogus"], ["--preset", "bad"]):
        native("encode", src, "bad.mp4", *args, fail=True)
    Path("existing.mp4").write_bytes(b"keep me")
    Path("link.mp4").symlink_to("missing.mp4")
    for out in ["existing.mp4", "link.mp4", src]:
        native("encode", src, out, fail=True)
    assert Path("existing.mp4").read_bytes() == b"keep me" and Path("link.mp4").is_symlink()
    Path("broken.mp4").write_bytes(Path(src).read_bytes()[:-8192])
    native("decode", "broken.mp4", fail=True)
    native("encode", "broken.mp4", "bad.mp4", fail=True)
    native("encode", src, "bad.mp4", limit=True, fail=True)
    native("decode", src, "bad.y4m", limit=True, fail=True)
    native("encode", "https://invalid.example/a", "bad.mp4", fail=True)
    assert not Path("bad.mp4").exists() and not Path("bad.y4m").exists()
    print("Invalid flags, damaged media, existing files, symlinks, local paths and write failures passed")


if __name__ == "__main__":
    version = re.search(r'^\s*version: "(\d+\.\d+\.\d+)"$', (ROOT / "package.blood").read_text(), re.M)[1]
    assert run(TOOL, "--version").strip() == f"bloodflow {version}"
    assert f"blood pkg add github:hiftikha/bloodflow@v{version} " in (ROOT / "README.md").read_text()
    with tempfile.TemporaryDirectory() as temp:
        os.chdir(temp)
        src = "source with spaces.mp4"
        run(*FF, "-f", "lavfi", "-i", "testsrc2=s=320x180:r=30:d=1.1",
            "-f", "lavfi", "-i", "sine=r=48000:d=1.1", "-map", "0:v", "-map", "1:a", "-map", "1:a",
            "-c:v", "libx264", "-bf", "3", "-c:a", "aac", "-metadata:s:a:1", "language=fra",
            "-movflags", "+faststart", src)
        roundtrip(src)
        for demo in ("codec-demo", "codec-c"):
            dest = f"from-{demo}.mp4"
            assert run(ROOT / "build" / demo, src, dest).strip() == "Verified 33 frames."
            playback(src, dest)
        print("Direct Blood and C library round trips passed")
        encoders(src)
        formats(src)
        metadata(src)
        failures(src)
