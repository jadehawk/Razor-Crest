#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
g++ -std=c++17 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -Isrc src/AudiobookMetadata.cpp test/host/test_metadata.cpp -o "$d/test"
ASAN_OPTIONS=detect_leaks=1 "$d/test" "$@"
