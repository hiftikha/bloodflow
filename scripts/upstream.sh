#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
bash scripts/setup.sh upstream
if [[ -n ${SAMPLES:-} ]]; then
    export SAMPLES="$(cd "$SAMPLES" && pwd)"
fi
(
    cd .local/ffmpeg
    ./configure --disable-debug --disable-doc --disable-ffplay --disable-network \
        --disable-autodetect --enable-videotoolbox --enable-audiotoolbox > ../configure.log
    make -j6 fate-list > ../fate-list.txt
    make -n fate-list SAMPLES=/tmp/fate-index-only | tail -1 > ../all-fate.txt
    make fate-clear-reports
)
rc=0
make -C .local/ffmpeg -j6 -k fate fate-hw >.local/fate.log 2>&1 || rc=1
python3 scripts/fate.py || rc=1
bash .local/ffturbo/tests/verify.sh "${FFTURBO:-$(command -v ffturbo)}" >results/ffturbo.log 2>&1 || rc=1
cat results/ffturbo.log
exit "$rc"
