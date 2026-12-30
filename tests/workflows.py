"""Exercise user-facing commands and the Python API through the shipped executables."""
from pathlib import Path
import json
import os
import shutil
import subprocess
import sys
import tempfile

from check import check_cut, decode, packets, run
from smart import ROOT, pcm, verify

sys.path.insert(0, str(ROOT / "python"))
import bloodflow as bf

TOOL = str(ROOT / "build/bloodflow")
FF = ["ffmpeg", "-v", "error", "-nostdin"]


def reject(*args):
    p = subprocess.run([TOOL, *args], capture_output=True, timeout=20)
    assert p.returncode and p.stderr, (p.returncode, p.stdout, p.stderr)


def revisions(tmp):
    src = tmp / "current.mp4"
    shutil.copyfile("reordered.mp4", src)
    first, second, third = [tmp / f"version {i}.mp4" for i in range(3)]
    plan = [(500, 4500), (7500, 11500)]
    with bf.Session(src) as edit:
        assert edit.export(first, plan) == dict(copied=192, encoded=48, reused=0)
        try:
            edit.export(first, plan)
            assert False, "overwrite"
        except ValueError:
            pass
        assert edit.export(second, plan) == dict(copied=192, reused=48, encoded=0)
        assert packets(first)[1] == packets(second)[1]
        changed = [(600, 4500), plan[1]]
        stats = edit.export(third, changed)
        assert stats == dict(copied=192, reused=15, encoded=30)
        verify(third, src, [(18,135), (225,345)], stats,
               packets(src)[1], [pcm(src, i) for i in range(2)])
        restored = tmp / "restored.mp4"
        assert edit.export(restored, plan) == dict(copied=192, reused=48, encoded=0)
        assert packets(restored)[1] == packets(first)[1]
        # Replace the file under the same path. Equal frame numbers alone
        # must never cause a cache hit on the new media.
        shutil.copyfile("cut.mp4", src)
        result = edit.export(tmp/"changed.mp4", plan)
        assert not result["reused"] and result["encoded"]
    print("replay, partial cache hits, source replacement and overwrite checks passed")


def subtitles(tmp):
    cues = tmp / "cues.srt"
    cues.write_text("1\n00:00:00,100 --> 00:00:03,500\nCrosses cuts\n\n"
                    "2\n00:00:03,900 --> 00:00:04,400\nLast\n")
    src, dst = tmp / "subtitles.mp4", tmp / "trimmed.mp4"
    run(*FF, "-i", "reordered.mp4", "-i", cues, "-map", "0", "-map", "1:s",
        "-c", "copy", "-c:s", "mov_text", "-metadata:s:s:0", "language=eng", src)
    assert bf.trim(src, dst, [(500,1500), (2500,4100)])["engine"] == "smart"
    tracks = bf.probe(dst)
    assert [s["codec_name"] for s in tracks] == ["h264", "aac", "aac", "mov_text"]
    assert tracks[-1]["tags"]["language"] == "eng"
    srt = run(*FF, "-i", dst, "-map", "0:s", "-f", "srt", "-")
    assert "00:00:00,000 --> 00:00:01,000\nCrosses cuts" in srt, srt
    assert "00:00:01,000 --> 00:00:02,000\nCrosses cuts" in srt, srt
    assert "00:00:02,400 --> 00:00:02,600\nLast" in srt, srt
    run("../build/decode", dst, "78")
    print("mov_text clipped, split, rebased and decoded with both audio tracks")


def silence(tmp):
    src, dst = tmp / "speech.mp4", tmp / "speech cut.mp4"
    run(*FF, "-f", "lavfi", "-i", "testsrc2=size=320x240:r=30:d=6", "-f", "lavfi",
        "-i", "aevalsrc=if(between(t\\,1\\,2)+between(t\\,3\\,5)\\,0.4*sin(2*PI*440*t)\\,0):s=48000:d=6",
        "-c:v", "libx264", "-g", "30", "-sc_threshold", "0", "-c:a", "aac", src)
    args = [TOOL, "silence", src, dst, "--pad", "0.1"]
    keep = json.loads(run(*args, "--preview"))["keep_ms"]
    assert not dst.exists()
    assert len(keep) == 2 and all(abs(a-b) < 15 for a,b in zip(sum(keep, []), [900,2100,2900,5100])), keep
    assert json.loads(run(*args))["keep_ms"] == keep
    assert abs(bf.milliseconds(bf.probe(dst)[0]) - 3400) < 70
    reject("silence", src, tmp/"quiet.mp4", "--noise", "0")
    assert not (tmp/"quiet.mp4").exists()
    print("silence detection, preview, padding, export and all-quiet handling passed")


def fallback(tmp):
    video = tmp / "hevc.mp4"
    assert bf.trim("scale.mp4", video, [(500,900),(1500,2000)]) == dict(engine="ffmpeg", encoded=27)
    decode(video, 27)
    src = tmp / "uneven.mov"
    run(*FF, "-f", "lavfi", "-i", "testsrc2=size=320x240:r=30:d=3", "-vf",
        "select='lt(t,1)+gte(t,2)+not(mod(n,2))'", "-fps_mode", "vfr", "-c:v", "libx264", src)
    dst = tmp / "uneven cut.mp4"
    assert bf.trim(src, dst, [(500,2500)]) == dict(engine="ffmpeg", encoded=45)
    pts = sorted(p[0] for p in packets(dst)[1][0])
    assert len(set(b-a for a,b in zip(pts,pts[1:]))) == 2
    run(*FF, "-xerror", "-i", dst, "-f", "null", "-")
    out = tmp / "missing.mp4"
    reject("trim", src, out, "1001", "1002")
    reject("trim", src, out, "100", "9000")
    reject("trim", src, out, "5", "9", "4", "10")
    reject("trim", src, out, "--from", "00:61", "--to", "03:00")
    assert not out.exists()
    print("HEVC, VFR, clock syntax and empty/out-of-bounds rejection passed")


def main():
    os.chdir(ROOT / ".work")
    with tempfile.TemporaryDirectory(dir=".") as temp:
        tmp = Path(temp)
        spans = [(3200,6400),(14400,17600),(25600,28800)]
        src = packets("cut.mp4")
        dst = tmp / "clock.mp4"
        assert json.loads(run(TOOL, "trim", "cut.mp4", dst, "--from", "00:03.2",
                              "--to", "00:06.400")) == {"engine": "copy"}
        check_cut(src, dst, spans[:1])
        rendered = tmp / "native HEVC.mp4"
        counts = bf.encode(dst, rendered, codec="hevc", hardware=True, bitrate="5M")
        assert counts["encoded"] == counts["hardware_frames"] == 96
        assert bf.decode(rendered)["decoded"] == 96
        assert bf.decode(rendered, hardware=True)["hardware_frames"] == 96
        print("Python HEVC encode, software decode and hardware decode passed")
        bf.split("cut.mp4", tmp, spans)
        for i, span in enumerate(spans):
            check_cut(src, tmp / f"clip-{i}.mp4", [span])
        reject("split", "cut.mp4", tmp, "3200", "6400")
        print("one input, three verified exports and clock syntax passed")
        assert json.loads(run(TOOL, "split", "cut.mp4", tmp/"seconds", "--every", "9.6")) == {
            "clips": 4, "engines": {"copy": 4}}
        check_cut(src, tmp/"seconds/clip-3.mp4", [(28800,32000)])
        reject("split", "cut.mp4", tmp/"seconds", "--every", "9.6")
        assert bf.every("reordered.mp4", tmp/"mixed", 7000) == {"clips": 2, "engines": {"smart": 2}}
        decode(tmp/"mixed/clip-1.mp4", 174)
        subtitles(tmp)
        silence(tmp)
        fallback(tmp)
        revisions(tmp)
        assert not list(tmp.glob("*.hflow.*"))


if __name__ == "__main__":
    main()
