#!/bin/sh
# 0328: download only. The patch lands next to this script as
# 0288-gran-write.patch and is applied by build.sh's *.patch loop AFTER
# 0003-0287 (alphabetical order). Do NOT git apply here: at *.sh time the
# sweet source files do not exist yet (xnu-46 failure), and cd elsewhere
# misapplies into the clone (xnu-45 failure).
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0288-gran-write.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/ffCv3bPJzg" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0328: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "162903" ]; then
    echo "0328: fetched $N bytes, expected 162903" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "8caa5c88789e4c6f74014d3c8b46c5ea" ]; then
    echo "0328: md5 $M != 8caa5c88789e4c6f74014d3c8b46c5ea" >&2
    exit 1
fi
echo "0328: patch fetched, $N bytes md5 $M"
