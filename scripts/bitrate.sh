#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.work"
trap 'rm -f calm.mp4 t25.mp4' EXIT
ffmpeg -v error -nostdin -y -f lavfi -i "smptehdbars=size=3840x2160:rate=30:duration=6,noise=alls=2:allf=u,drawbox=x=mod(t*60\,3600):y=900:w=160:h=160:t=fill,format=yuv420p" \
    -c:v libx264 -preset ultrafast -crf 8 -g 60 calm.mp4
echo "requested_bps,minimum_bps,observed_bps"
for i in 1 2 3; do
    ffturbo calm.mp4 -o t25.mp4 --codec hevc --bitrate 20M -y -q
    echo "20000000,10000000,$(ffprobe -v error -select_streams v:0 -show_entries stream=bit_rate -of csv=p=0 t25.mp4)"
done
