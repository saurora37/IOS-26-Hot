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
            "https://aka.doubaocdn.com/s/uFfSW5bu9a" -o "$OUT" && [ -s "$OUT" ]; then
        break
    fi
    n=$((n+1))
    echo "0335: fetch attempt $n failed, retrying" >&2
    sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "14115" ]; then
    echo "0335: fetched $N bytes, expected 14115" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "0b5d710dbb3dd6eda48c1f7aa56c1867" ]; then
    echo "0335: md5 $M != 0b5d710dbb3dd6eda48c1f7aa56c1867" >&2
    exit 1
fi
echo "0335: patch fetched, $N bytes md5 $M"
