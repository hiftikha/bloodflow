#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.work"
# Repeat the encoded video to isolate the cost of visiting dropped media.
# Regenerate continuous audio so the loop creates no extra AAC priming packets.
duration=${1:-160}
output=${2:-long.mp4}
ffmpeg -v error -nostdin -y -stream_loop "$((duration / 32 - 1))" -i cut.mp4 \
    -f lavfi -i "sine=f=431:r=48000:d=$duration" -f lavfi -i "sine=f=709:r=48000:d=$duration" \
    -map 0:v -map 1:a -map 2:a -c:v copy -bsf:v setts=pts=N*512:dts=N*512:duration=512 -c:a aac -b:a 128k -movflags +faststart "$output"
