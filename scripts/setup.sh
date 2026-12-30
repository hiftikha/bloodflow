#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p .local .work build results
cd .local

fetch() {
    local path=$1 sha=$2 url=$3
    if [[ ! -f "$path" ]]; then
        curl -fLsS --retry 2 "$url" -o "$path.part"
        mv "$path.part" "$path"
    fi
    echo "$sha  $path" | shasum -a 256 -c -
}
if [[ $(uname -sm) != "Darwin arm64" ]]; then
    echo "This experiment targets Apple Silicon macOS." >&2
    exit 1
fi
if [[ ! -x blood/blood ]]; then
    fetch blood.tar.gz cc95dee3f8a31e936fe7514a99278d6b0498cbb72079a117b37cb08515e1ce2a \
        https://github.com/anomalyco/blood/releases/download/v0.0.27/blood-0.0.27-macos-arm64.tar.gz
    mkdir -p blood
    tar -xzf blood.tar.gz -C blood
fi
blood/blood --version
if [[ ${1:-} == upstream ]]; then
    fetch ffturbo.tgz 3c4752ae59da4b0d22b71ea0d79e71720346a8c5c5414cfb2069f5bb775f3b8f \
        https://codeload.github.com/davidondrej/ffturbo/tar.gz/37de3c02b600750583d90e30f25d0396c25e3097
    fetch ffmpeg.tgz 4ae3618b0d38a14bb8f86a6b90de63c4b6b55d4de8e812a4900d07d2188b54de \
        https://codeload.github.com/FFmpeg/FFmpeg/tar.gz/74e4393595cf2b5857f0da925c4e0dd74ea306e5
    for name in ffmpeg ffturbo; do
        mkdir -p "$name"
        tar -xzf "$name.tgz" --strip-components 1 -C "$name"
    done
fi
