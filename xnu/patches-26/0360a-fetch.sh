#!/bin/sh
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0360-gpuflip-splashstage.patch"
rm -f "$OUT"
n=0
while [ $n -lt 8 ]; do
    if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 -A "Mozilla/5.0" "https://aka.doubaocdn.com/s/Vu5NTzgq9i" -o "$OUT" && [ -s "$OUT" ]; then break; fi
    n=$((n+1)); echo "0361: fetch attempt $n failed" >&2; sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
[ "$N" = "3926" ] || { echo "0361 bad size $N" >&2; exit 1; }
M=$(md5sum "$OUT" | awk '{print $1}')
[ "$M" = "c9d32aa23cfb9ae577c3dbabb69cb01b" ] || { echo "0361 bad md5 $M" >&2; exit 1; }
echo "0361: fetched $N bytes md5 $M"
# retrigger 0361b
# retrigger 0361c
# retrigger 0361d
# retrigger 0361e
# retrigger 0361f
# retrigger 0361g
