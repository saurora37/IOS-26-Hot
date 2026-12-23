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
            -A "Mozilla/5.0" "https://aka.doubaocdn.com/s/bU0Aglacu0" -o "$OUT" && [ -s "$OUT" ]; then
        break
    fi
    n=$((n+1))
    echo "0357: fetch attempt $n failed, retrying" >&2
    sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "15962" ]; then
    echo "0357: fetched $N bytes, expected 15962" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "9ae520ba354a28e8eaf93646e82b1e14" ]; then
    echo "0357: md5 $M != 9ae520ba354a28e8eaf93646e82b1e14" >&2
    exit 1
fi
echo "0357: patch fetched, $N bytes md5 $M"
