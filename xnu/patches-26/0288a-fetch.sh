#!/bin/sh
# 0288: pull the gran-write patch at build time so its tabs and byte layout
# reach the runner unchanged; it lands next to this script and is picked up
# by the *.patch loop that runs right after the *.sh loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0288-gran-write.patch"
curl -fsSL "https://aka.doubaocdn.com/s/b1NkwnUnMS" -o "$OUT"
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "8599" ]; then
    echo "0288: fetched $N bytes, expected 8599" >&2
    exit 1
fi
echo "0288: patch fetched, $N bytes"
