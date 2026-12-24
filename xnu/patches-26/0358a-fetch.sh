#!/bin/sh
# 0358: download only. Fixes 0357 GPUFLIP: 16KB-page 4GB pnum limit,
# accept VIG1 disabled (SRC0_ADDR/YSTRIDE0 zero), advance stage_next on scanned-slot drop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0358-gpuflip-4g-vig1.patch"
rm -f "$OUT"
n=0
while [ $n -lt 8 ]; do
    if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
            -A "Mozilla/5.0" "https://aka.doubaocdn.com/s/VGyXEtfcBY" -o "$OUT" && [ -s "$OUT" ]; then
        break
    fi
    n=$((n+1))
    echo "0358: fetch attempt $n failed, retrying" >&2
    sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "3761" ]; then
    echo "0358: fetched $N bytes, expected 3761" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "57556e5877df010f027dd0d6bf054ded" ]; then
    echo "0358: md5 $M != 57556e5877df010f027dd0d6bf054ded" >&2
    exit 1
fi
echo "0358: patch fetched, $N bytes md5 $M"
# arm backup trigger 2026-12-24T00:20Z
