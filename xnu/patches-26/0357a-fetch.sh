#!/bin/sh
# 0357: download only. Writes 0357-gpu-dpu-flip-single-layer.patch next to this
# script; build.sh's *.patch loop applies it AFTER 0351 and 0348.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0357-gpu-dpu-flip-single-layer.patch"
rm -f "$OUT"
n=0
while [ $n -lt 8 ]; do
    if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
            -A "Mozilla/5.0" "https://aka.doubaocdn.com/s/aH9mdiIaXj" -o "$OUT" && [ -s "$OUT" ]; then
        break
    fi
    n=$((n+1))
    echo "0357: fetch attempt $n failed, retrying" >&2
    sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "17187" ]; then
    echo "0357: fetched $N bytes, expected 17187" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "63745e061ff14fcb37e95fc612ca9404" ]; then
    echo "0357: md5 $M != 63745e061ff14fcb37e95fc612ca9404" >&2
    exit 1
fi
echo "0357: patch fetched, $N bytes md5 $M"
# CI retry trigger 2026-12-24T07:20Z (fresh queue branch)
