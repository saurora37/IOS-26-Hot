#!/bin/sh
# 0293: pull the patch at build time so its tabs and byte layout
# reach the runner unchanged; it lands next to this script and is picked up
# by the *.patch loop that runs right after the *.sh loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0288-gran-write.patch"
curl -fsSL "https://aka.doubaocdn.com/s/IfJkVvpik6" -o "$OUT"
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "22225" ]; then
    echo "0293: fetched $N bytes, expected 22225" >&2
    exit 1
fi
echo "0293: patch fetched, $N bytes"
