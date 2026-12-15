#!/bin/sh
# 0291: pull the gran-write patch at build time so its tabs and byte layout
# reach the runner unchanged; it lands next to this script and is picked up
# by the *.patch loop that runs right after the *.sh loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0288-gran-write.patch"
curl -fsSL "https://aka.doubaocdn.com/s/h4tUdkMjJt" -o "$OUT"
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "15685" ]; then
    echo "0291: fetched $N bytes, expected 15685" >&2
    exit 1
fi
echo "0291: patch fetched, $N bytes"
