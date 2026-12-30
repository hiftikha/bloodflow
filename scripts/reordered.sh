#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p .work
# The two chirps have different slopes to catch sample slips and swapped tracks.
ffmpeg -nostdin -y -v error -f lavfi -i testsrc2=s=1280x720:r=30:d=12.8 \
    -f lavfi -i 'aevalsrc=0.2*sin(2*PI*(310*t+50*t*t)):s=48000:d=12.8' \
    -f lavfi -i 'aevalsrc=0.2*sin(2*PI*(1200*t+91*t*t)):s=48000:d=12.8' \
    -map 0 -map 1 -map 2 -c:v libx264 -preset veryfast -crf 18 -bf 3 \
    -g 48 -keyint_min 48 -sc_threshold 0 -c:a aac -b:a 128k .work/reordered.mp4
