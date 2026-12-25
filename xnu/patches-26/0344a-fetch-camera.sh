#!/bin/sh
# 0344 camera preview patch: downloaded next to this script as
# 0344-sweet-raphael-camera-preview.patch and applied by build.sh's *.patch loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0344-sweet-raphael-camera-preview.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/9q7bi3CvUP" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0344: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "14307" ]; then
    echo "0344: fetched $N bytes, expected 14307" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "a53cbcf42d0e6cc50123ab37d3530eca" ]; then
    echo "0344: md5 $M != a53cbcf42d0e6cc50123ab37d3530eca" >&2
    exit 1
fi
echo "0344: camera preview patch fetched, $N bytes md5 $M"
