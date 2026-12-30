#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p .work
cd .work
# Closed GOPs, no B-frames. At 30 Hz and 48 kHz, 48 frames = 75 AAC packets.
ffmpeg -nostdin -v error -y -f lavfi -i testsrc2=s=1920x1080:r=30:d=32 \
    -f lavfi -i 'sine=f=431:r=48000:d=32' -f lavfi -i 'sine=f=709:r=48000:d=32' \
    -map 0:v -map 1:a -map 2:a -c:v libx264 -preset veryfast -crf 18 \
    -g 48 -keyint_min 48 -sc_threshold 0 -bf 0 -c:a aac -b:a 128k -movflags +faststart cut.mp4
ffmpeg -nostdin -v error -y -f lavfi -i testsrc2=s=3840x2160:r=30:d=8 \
    -f lavfi -i 'sine=f=431:r=48000:d=8' -c:v hevc_videotoolbox -b:v 32M -tag:v hvc1 \
    -g 60 -c:a aac -movflags +faststart scale.mp4
