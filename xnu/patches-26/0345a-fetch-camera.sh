#!/bin/sh
# 0345 camera kmem_xnu include fix: downloaded next to this script as
# 0345-sweet-raphael-camera-kmem-xnu.patch and applied by build.sh's *.patch loop.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0345-sweet-raphael-camera-kmem-xnu.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/U6JKFzAeAn" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0345: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "332" ]; then
    echo "0345: fetched $N bytes, expected 332" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "4dff12d6fc5d8fb81c5597472d9ccae3" ]; then
    echo "0345: md5 $M != 4dff12d6fc5d8fb81c5597472d9ccae3" >&2
    exit 1
fi
echo "0345: camera kmem_xnu patch fetched, $N bytes md5 $M"
