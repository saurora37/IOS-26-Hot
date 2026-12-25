#!/bin/sh
# 0343 camera stage-B patch: downloaded next to this script as
# 0343-sweet-raphael-camera-stage-b.patch and applied by build.sh's *.patch loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0343-sweet-raphael-camera-stage-b.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/6eeijw5Wg4" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0343: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "78774" ]; then
    echo "0343: fetched $N bytes, expected 78774" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "5ffc128cec0d363d3f78d2765d6b254d" ]; then
    echo "0343: md5 $M != 5ffc128cec0d363d3f78d2765d6b254d" >&2
    exit 1
fi
echo "0343: camera stage-B patch fetched, $N bytes md5 $M"
