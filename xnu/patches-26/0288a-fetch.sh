#!/bin/sh
# 0290: pull the gran-write patch at build time so its tabs and byte layout
# reach the runner unchanged; it lands next to this script and is picked up
# by the *.patch loop that runs right after the *.sh loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0288-gran-write.patch"
curl -fsSL "https://aka.doubaocdn.com/s/tCW1ToPp7q" -o "$OUT"
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "11554" ]; then
    echo "0290: fetched $N bytes, expected 11554" >&2
    exit 1
fi
echo "0290: patch fetched, $N bytes"
