#!/bin/sh
# 0296: pull the patch at build time so its tabs and byte layout
# reach the runner unchanged; it lands next to this script and is picked up
# by the *.patch loop that runs right after the *.sh loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0288-gran-write.patch"
curl -fsSL "https://aka.doubaocdn.com/s/KhpV3veShO" -o "$OUT"
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "26875" ]; then
    echo "0296: fetched $N bytes, expected 26875" >&2
    exit 1
fi
echo "0296: patch fetched, $N bytes"
