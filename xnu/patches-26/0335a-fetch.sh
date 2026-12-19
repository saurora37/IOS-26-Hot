#!/bin/sh
# 0335: download only. The patch lands next to this script as
# 0335-rdar-pm8150b-haptic.patch and is applied by build.sh's *.patch loop AFTER
# 0334 (alphabetical order).
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0335-rdar-pm8150b-haptic.patch"
n=0
while [ $n -lt 8 ]; do
    if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
            "https://aka.doubaocdn.com/s/baPk5ujWLD" -o "$OUT" && [ -s "$OUT" ]; then
        break
    fi
    n=$((n+1))
    echo "0335: fetch attempt $n failed, retrying" >&2
    sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "14061" ]; then
    echo "0335: fetched $N bytes, expected 14061" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "c640beeed69832b70c8ed885ef1f1d76" ]; then
    echo "0335: md5 $M != c640beeed69832b70c8ed885ef1f1d76" >&2
    exit 1
fi
echo "0335: patch fetched, $N bytes md5 $M"
