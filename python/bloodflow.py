#!/usr/bin/env python3
"""Bloodflow CLI companion and dependency-free Python client. Times are milliseconds."""
import argparse
from decimal import Decimal
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


def executable():
    here = Path(__file__).resolve().parent
    for path in (here / "bloodflow", here.parent / "build/bloodflow"):
        if path.is_file():
            return str(path)
    return shutil.which("bloodflow") or "bloodflow"


def bounds(ranges, adjacent=False):
    flat = []
    for start, stop in ranges:
        if type(start) is not int or type(stop) is not int or not 0 <= start < stop <= 2147483647:
            raise ValueError("Expected nonempty integer millisecond ranges")
        if flat and (start < flat[-1] or (start == flat[-1] and not adjacent)):
            raise ValueError("Expected ordered, separated ranges")
        flat.extend([start, stop])
    if not flat:
        raise ValueError("No frames selected")
    return list(map(str, flat))


def trim(source, output, ranges):
    """Return the chosen engine and any native frame counters."""
    return json.loads(subprocess.check_output(
        [executable(), "trim", source, output, *bounds(ranges)]))


def _video(command, source, output, options):
    paths = [os.fspath(source)]
    if output is not None:
        paths.append(os.fspath(output))
    if any(p in ("-", b"-") for p in paths):
        raise ValueError("Use the CLI for pixel pipes")
    return json.loads(subprocess.check_output([executable(), command, *options, "--", *paths]))


def encode(source, output, *, codec="h264", hardware=False, crf=None, preset=None,
           bitrate=None, video_only=False):
    """Encode a complete local video to a new MP4. Return the measured frame counts."""
    options = ["--codec", codec]
    if hardware:
        options.append("--hardware")
    if video_only:
        options.append("--video-only")
    for flag, value in (("--crf", crf), ("--preset", preset), ("--bitrate", bitrate)):
        if value is not None:
            options.extend([flag, str(value)])
    return _video("encode", source, output, options)


def decode(source, output=None, *, hardware=False):
    """Check every picture or save decoded pixels to a new .y4m or .yuv file."""
    return _video("decode", source, output, ["--hardware"] if hardware else [])


def split(source, directory, ranges):
    """Write clip-0.mp4, clip-1.mp4, etc. Requires exact packet boundaries."""
    subprocess.run([executable(), "split", source, directory, *bounds(ranges, adjacent=True)], check=True)


def every(source, directory, interval_ms):
    """Export fixed-length clips, preserving the final partial interval."""
    if type(interval_ms) is not int or interval_ms <= 0:
        raise ValueError("Expected a positive interval in milliseconds")
    directory = Path(directory)
    video, _ = layout(probe(source))
    end = math.floor(milliseconds(video))
    if end <= 0 or end > 2147483647:
        raise ValueError("Unsupported video duration")
    starts = range(0, end, interval_ms)
    directory.mkdir(exist_ok=True)
    for i in range(len(starts)):
        if os.path.lexists(directory / f"clip-{i}.mp4"):
            raise FileExistsError(f"clip-{i}.mp4 already exists")
    # Bound both argv size and the number of names held by the native planner.
    # A strict split can publish a prefix. Only retry missing clips inside
    # our private staging directory, never accept an existing user output.
    engines = {}
    for base in range(0, len(starts), 256):
        spans = [(a, min(end, a + interval_ms)) for a in starts[base:base+256]]
        with tempfile.TemporaryDirectory(dir=directory) as stage:
            attempt = subprocess.run([executable(), "split", source, stage,
                                      *bounds(spans, adjacent=True)], stderr=subprocess.PIPE)
            if attempt.returncode not in (0, 1):
                raise RuntimeError(attempt.stderr.decode(errors="replace"))
            for i, span in enumerate(spans):
                path = Path(stage) / f"clip-{i}.mp4"
                mode = "copy" if path.exists() else trim(source, path, [span])["engine"]
                os.link(path, directory / f"clip-{base+i}.mp4")
                path.unlink()
                engines[mode] = engines.get(mode, 0) + 1
    return dict(clips=len(starts), engines=engines)


class Session:
    """One interactive editor per context. Only native smart edits, one caller at a time."""
    def __init__(self, source):
        self.source = source
        self.worker = None

    def __enter__(self):
        if self.worker is not None:
            raise RuntimeError("Session already open")
        self.worker = subprocess.Popen([executable(), "revise", self.source], stdin=subprocess.PIPE,
                                       stdout=subprocess.PIPE, text=True, encoding="utf-8")
        return self

    def export(self, output, ranges):
        path = os.fspath(output)
        if not path or any(c in path for c in "\t\r\n\0"):
            raise ValueError("Expected a single-line output path without tabs")
        line = "\t".join([path, *bounds(ranges)]) + "\n"
        if len(line.encode()) > 65536:
            raise ValueError("Edit exceeds the 64 KiB session protocol limit")
        if self.worker is None:
            raise RuntimeError("Use Session as a context manager")
        self.worker.stdin.write(line)
        self.worker.stdin.flush()
        result = self.worker.stdout.readline()
        if not result:
            raise RuntimeError("Bloodflow session closed unexpectedly")
        status, copied, encoded, reused = map(int, result.split())
        if status != 1:
            raise ValueError("Invalid edit" if status == -1 else "Check media and output path")
        return dict(copied=copied, encoded=encoded, reused=reused)

    def __exit__(self, kind, value, traceback):
        worker, self.worker = self.worker, None
        with worker:
            worker.stdin.close()
        if worker.returncode and not kind:
            raise subprocess.CalledProcessError(worker.returncode, worker.args)


def probe(source):
    path = Path(source).resolve(strict=True)
    if not path.is_file():
        raise ValueError("Expected a local media file")
    return json.loads(subprocess.check_output([
        "ffprobe", "-v", "error", "-protocol_whitelist", "file", "-show_streams",
        "-of", "json", path]))["streams"]


def layout(streams):
    video = [s for s in streams if s["codec_type"] == "video"]
    audio = [s for s in streams if s["codec_type"] == "audio"]
    if len(video) != 1 or video[0]["disposition"]["attached_pic"]:
        raise ValueError("Expected one video track")
    return video[0], audio


def milliseconds(stream):
    return Fraction(stream["duration_ts"]) * Fraction(stream["time_base"]) * 1000


def transcode(source, output, ranges):
    """Fallback for local SDR video and audio. Do not silently discard extra tracks."""
    bounds(ranges)
    source = Path(source).resolve(strict=True)
    output = Path(output).absolute()
    if os.path.lexists(output):
        raise FileExistsError(output)
    streams = probe(source)
    video, audio = layout(streams)
    if 1 + len(audio) != len(streams):
        raise ValueError("FFmpeg fallback would drop subtitles or other tracks. Use explicit FFmpeg mapping.")
    if (video.get("color_transfer") in ("smpte2084", "arib-std-b67") or
            video.get("pix_fmt") not in ("yuv420p", "yuvj420p", "nv12")):
        raise ValueError("Fallback requires 8-bit SDR 4:2:0 video")
    if any(s.get("start_pts") != 0 or "duration_ts" not in s for s in streams):
        raise ValueError("Fallback requires zero-based tracks with known durations")
    if any(milliseconds(s) < ranges[-1][1] for s in streams):
        raise ValueError("Range extends beyond a media track")
    # Verify that no range vanished on a sparse/VFR time grid. Count packets
    # in presentation time, independently from FFmpeg's trim/concat filters.
    from bisect import bisect_right
    edges = [int(t) for t in bounds(ranges)]
    counts = [0] * len(ranges)
    base = Fraction(video["time_base"]) * 1000
    with subprocess.Popen(["ffprobe", "-v", "error", "-protocol_whitelist", "file",
                           "-select_streams", "v:0", "-show_entries", "packet=pts",
                           "-of", "csv=p=0", source], text=True, stdout=subprocess.PIPE) as proc:
        for line in proc.stdout:
            pts = line.partition(",")[0].strip()
            if pts:
                i = bisect_right(edges, int(pts) * base)
                if i % 2:
                    counts[i // 2] += 1
    if proc.returncode or not all(counts):
        raise ValueError("Invalid video timeline or an empty range")
    graph, segments = [], []
    for i, (start, stop) in enumerate(ranges):
        for j, stream in enumerate([video, *audio]):
            name = f"[s{i}_{j}]"
            prefix = "a" if j else ""
            graph.append(f"[0:{stream['index']}]{prefix}trim=start={start}ms:end={stop}ms,"
                         f"{prefix}setpts=PTS-STARTPTS{name}")
            segments.append(name)
    outputs = [f"[o{j}]" for j in range(1 + len(audio))]
    graph.append("".join(segments) + f"concat=n={len(ranges)}:v=1:a={len(audio)}" + "".join(outputs))
    print("Native edit unavailable. Transcoding to H.264/AAC with FFmpeg.", file=sys.stderr)
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        path = Path(temp) / "render.mp4"
        cmd = ["ffmpeg", "-v", "error", "-nostdin", "-xerror", "-protocol_whitelist", "file",
               "-i", source, "-filter_complex", ";".join(graph)]
        for label in outputs:
            cmd.extend(["-map", label])
        for i, stream in enumerate(audio):
            lang = stream.get("tags", {}).get("language", "und")
            cmd.extend([f"-metadata:s:a:{i}", f"language={lang}"])
        subprocess.run([*cmd, "-fps_mode:v", "vfr", "-c:v", "libx264", "-preset", "veryfast",
                        "-crf", "18", "-c:a", "aac", "-b:a", "160k", path], check=True)
        out_video, out_audio = layout(probe(path))
        if len(audio) != len(out_audio) or int(out_video.get("nb_frames", 0)) != sum(counts):
            raise ValueError("Transcode did not preserve selected frame count and track layout")
        os.link(path, output)
    return dict(engine="ffmpeg", encoded=sum(counts))


def speech_ranges(source, noise=-35, minimum=0.6, pad=0.12):
    """Keep speech with padding. Inspect the first audio track for quiet intervals."""
    if not (-100 <= noise <= 0 and 0 < minimum <= 3600 and 0 <= pad <= 3600):
        raise ValueError("Invalid noise level, minimum silence duration or padding")
    video, audio = layout(probe(source))
    if not audio or audio[0].get("start_pts") != 0 or video.get("start_pts") != 0:
        raise ValueError("Silence removal requires zero-based audio and video")
    duration = math.floor(milliseconds(video))
    events = subprocess.check_output([
        "ffmpeg", "-nostdin", "-v", "error", "-xerror", "-protocol_whitelist", "file",
        "-i", Path(source).resolve(), "-map", "0:a:0", "-af",
        f"silencedetect=noise={float(noise)}dB:d={float(minimum)},ametadata=mode=print:file=-",
        "-f", "null", "-"], text=True)
    keep, cursor, quiet = [], 0, None
    padding = round(1000 * pad)
    for kind, value in re.findall(r"^lavfi\.silence_(start|end)=([^\n]+)", events, re.M) + [("end", str(duration / 1000))]:
        t = min(duration, max(0, round(float(value) * 1000)))
        if kind == "start":
            quiet = t
        elif quiet is not None:
            left = min(duration, quiet + padding) if quiet else 0
            right = max(0, t - padding) if t < duration else duration
            if right > left:
                if left > cursor:
                    keep.append((cursor, left))
                cursor = right
            quiet = None
    if cursor < duration:
        keep.append((cursor, duration))
    return keep


def clock(text):
    if not re.fullmatch(r"(?:\d+:){0,2}\d+(?:\.\d{1,3})?", text):
        raise ValueError("Expected seconds, MM:SS or HH:MM:SS.mmm")
    seconds = Decimal(0)
    for i, field in enumerate(text.split(":")):
        if i and Decimal(field) >= 60:
            raise ValueError("Minute and second fields must be below 60")
        seconds = seconds * 60 + Decimal(field)
    return int(seconds * 1000)


def main():
    parser = argparse.ArgumentParser(prog="bloodflow")
    sub = parser.add_subparsers(dest="mode", required=True)
    for mode in ("silence", "trim", "split", "fallback"):
        p = sub.add_parser(mode)
        p.add_argument("input")
        p.add_argument("output")
        if mode == "silence":
            p.add_argument("--noise", type=float, default=-35)
            p.add_argument("--minimum", type=float, default=0.6)
            p.add_argument("--pad", type=float, default=0.12)
            p.add_argument("--preview", action="store_true")
        elif mode == "split":
            p.add_argument("--every", required=True)
        elif mode == "trim":
            p.add_argument("--from", dest="start", required=True)
            p.add_argument("--to", dest="stop", required=True)
        else:
            p.add_argument("ms", nargs="+", type=int)
    args = parser.parse_args()
    if args.mode == "fallback":
        if len(args.ms) % 2:
            parser.error("Expected start/end pairs")
        return transcode(args.input, args.output, list(zip(args.ms[::2], args.ms[1::2])))
    if args.mode == "split":
        return every(args.input, args.output, clock(args.every))
    if args.mode == "trim":
        return trim(args.input, args.output, [(clock(args.start), clock(args.stop))])
    keep = speech_ranges(args.input, args.noise, args.minimum, args.pad)
    if args.preview:
        return dict(keep_ms=keep)
    return dict(keep_ms=keep, **trim(args.input, args.output, keep))


if __name__ == "__main__":
    try:
        print(json.dumps(main()))
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(f"bloodflow: {error}")
