#!/bin/sh
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0359-gpuflip-lowstage.patch"
rm -f "$OUT"
n=0
while [ $n -lt 8 ]; do
    if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 -A "Mozilla/5.0" "https://aka.doubaocdn.com/s/OTC7k3zK1k" -o "$OUT" && [ -s "$OUT" ]; then break; fi
    n=$((n+1)); echo "0359: fetch attempt $n failed" >&2; sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
[ "$N" = "9312" ] || { echo "0359 bad size $N" >&2; exit 1; }
M=$(md5sum "$OUT" | awk '{print $1}')
[ "$M" = "e5db1ba172b395d0ac28b5ed347291e4" ] || { echo "0359 bad md5 $M" >&2; exit 1; }
echo "0359: fetched $N bytes md5 $M"
# retrigger attempt 2
