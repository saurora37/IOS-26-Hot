#!/bin/sh
# 0347 persistent rear camera session: downloaded next to this script as
# 0347-sweet-raphael-camera-persistent-session.patch and applied by build.sh's *.patch loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0347-sweet-raphael-camera-persistent-session.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/jkO9o7fPMs" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0347: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "28579" ]; then
    echo "0347: fetched $N bytes, expected 28579" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "0fee0182d6710bc4d856307347f96668" ]; then
    echo "0347: md5 $M != 0fee0182d6710bc4d856307347f96668" >&2
    exit 1
fi
echo "0347: camera persistent-session patch fetched, $N bytes md5 $M"
