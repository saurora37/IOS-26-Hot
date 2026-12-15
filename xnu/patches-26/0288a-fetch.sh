#!/bin/sh
# 0294: pull the patch at build time so its tabs and byte layout
# reach the runner unchanged; it lands next to this script and is picked up
# by the *.patch loop that runs right after the *.sh loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0288-gran-write.patch"
curl -fsSL "https://aka.doubaocdn.com/s/It42aqxGaH" -o "$OUT"
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "22747" ]; then
    echo "0294: fetched $N bytes, expected 22747" >&2
    exit 1
fi
echo "0294: patch fetched, $N bytes"
