#!/bin/sh
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0360-gpuflip-splashstage.patch"
rm -f "$OUT"
n=0
while [ $n -lt 8 ]; do
    if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 -A "Mozilla/5.0" "https://aka.doubaocdn.com/s/xU05IxspGe" -o "$OUT" && [ -s "$OUT" ]; then break; fi
    n=$((n+1)); echo "0360: fetch attempt $n failed" >&2; sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
[ "$N" = "3588" ] || { echo "0360 bad size $N" >&2; exit 1; }
M=$(md5sum "$OUT" | awk '{print $1}')
[ "$M" = "d8f3d8a6f352bc2734eea2ed83d0e94b" ] || { echo "0360 bad md5 $M" >&2; exit 1; }
echo "0360: fetched $N bytes md5 $M"
