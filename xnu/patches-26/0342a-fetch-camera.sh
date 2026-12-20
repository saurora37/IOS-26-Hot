#!/bin/sh
# 0342 camera stage-A patch: downloaded next to this script as
# 0342-sweet-raphael-camera-probe.patch and applied by build.sh's *.patch loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0342-sweet-raphael-camera-probe.patch"
n=0
while [ $n -lt 8 ]; do
    if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
            "https://aka.doubaocdn.com/s/2kkJKBgnLK" -o "$OUT" && [ -s "$OUT" ]; then
        break
    fi
    n=$((n+1))
    echo "0342: fetch attempt $n failed, retrying" >&2
    sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "50657" ]; then
    echo "0342: fetched $N bytes, expected 50657" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "dc4ebb33430654ac6a5aace2ec3d5692" ]; then
    echo "0342: md5 $M != dc4ebb33430654ac6a5aace2ec3d5692" >&2
    exit 1
fi
echo "0342: camera patch fetched, $N bytes md5 $M"
