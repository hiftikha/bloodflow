#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.work"
# A low-bitrate, indexed 1-hour slate. Exercise long sample tables without a
# multi-gigabyte fixture. Not a model of camera footage or encoder complexity.
ffmpeg -nostdin -v error -y -f lavfi -i 'smptebars=size=1920x1080:rate=30:duration=32' \
    -c:v libx264 -preset veryfast -bf 0 -g 48 -sc_threshold 0 -an hour-loop.mp4
ffmpeg -nostdin -v error -y -stream_loop 112 -i hour-loop.mp4 \
    -f lavfi -i 'sine=f=431:r=48000:d=3600' -t 3600 -map 0:v -map 1:a -c:v copy \
    -bsf:v setts=pts=N*512:dts=N*512:duration=512 -c:a aac -b:a 64k -movflags +faststart hour.mp4
