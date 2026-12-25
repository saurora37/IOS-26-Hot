#!/bin/sh
# 0346 camera preview held-header/full-read cache: downloaded next to this script as
# 0346-sweet-raphael-camera-read-cache.patch and applied by build.sh's *.patch loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0346-sweet-raphael-camera-read-cache.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/CqfLCPXEZi" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0346: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "7176" ]; then
    echo "0346: fetched $N bytes, expected 7176" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "dd9c9f1c01ac91303a6d321778fc7659" ]; then
    echo "0346: md5 $M != dd9c9f1c01ac91303a6d321778fc7659" >&2
    exit 1
fi
echo "0346: camera read-cache patch fetched, $N bytes md5 $M"
