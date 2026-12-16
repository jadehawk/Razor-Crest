#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
for f in src/helix-aac/*.c; do
  gcc -std=gnu17 -O2 -DUSE_DEFAULT_STDLIB -Isrc -c "$f" -o "$d/$(basename "$f").o"
done
g++ -std=c++17 -O2 -DUSE_DEFAULT_STDLIB -Isrc -c src/CompressedAudio.cpp -o "$d/decoder.o"
g++ -std=c++17 -O2 -Isrc test/host/test.cpp src/AudiobookTimeStretch.cpp "$d"/*.o -o "$d/test"
"$d/test" "$@"
