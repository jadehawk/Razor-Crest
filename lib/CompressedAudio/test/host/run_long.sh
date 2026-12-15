#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
flags=(-O1 -g -fsanitize=address -fno-omit-frame-pointer -DUSE_DEFAULT_STDLIB -Isrc)
for f in src/helix-aac/*.c; do
  gcc -std=gnu17 "${flags[@]}" -c "$f" -o "$d/$(basename "$f").o"
done
g++ -std=c++17 "${flags[@]}" -c src/CompressedAudio.cpp -o "$d/decoder.o"
g++ -std=c++17 "${flags[@]}" test/host/test_long.cpp "$d"/*.o -o "$d/test"
ASAN_OPTIONS=detect_leaks=1 "$d/test" "$@"
