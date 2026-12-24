#!/bin/sh
# 0359: download only. Allocate two 10 MB stage slots below 4GB separately,
# map them at GPU VA 0x30000000+, and use them when the main pool is above 4GB.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0359-gpuflip-lowstage.patch"
rm -f "$OUT"
n=0
while [ $n -lt 8 ]; do
    if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
            -A "Mozilla/5.0" "https://aka.doubaocdn.com/s/OTC7k3zK1k" -o "$OUT" && [ -s "$OUT" ]; then
        break
    fi
    n=$((n+1))
    echo "0359: fetch attempt $n failed, retrying" >&2
    sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "9312" ]; then
    echo "0359: fetched $N bytes, expected 9312" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "e5db1ba172b395d0ac28b5ed347291e4" ]; then
    echo "0359: md5 $M != e5db1ba172b395d0ac28b5ed347291e4" >&2
    exit 1
fi
echo "0359: patch fetched, $N bytes md5 $M"
# arm trigger 2026-12-24T00:55Z
