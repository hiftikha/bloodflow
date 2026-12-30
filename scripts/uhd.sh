#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p .work
ffmpeg -nostdin -y -v error -f lavfi -i testsrc2=s=3840x2160:r=30:d=12.8 \
    -f lavfi -i 'sine=f=431:r=48000:d=12.8' -f lavfi -i 'sine=f=709:r=48000:d=12.8' \
    -map 0 -map 1 -map 2 -c:v libx264 -preset veryfast -crf 18 -bf 3 \
    -g 48 -keyint_min 48 -sc_threshold 0 -c:a aac -b:a 128k .work/uhd.mp4
