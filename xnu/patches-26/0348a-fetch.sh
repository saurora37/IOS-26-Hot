#!/bin/sh
# 0348: download only. The patch lands next to this script as
# 0348-sweet-gpu-stage-dst-flush.patch and is applied by build.sh's *.patch loop AFTER
# 0339 (alphabetical order). Do NOT git apply here: at *.sh time the sweet
# source files do not exist yet.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0348-sweet-gpu-stage-dst-flush.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/pW26yG2hwB" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0348: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "1088" ]; then
    echo "0348: fetched $N bytes, expected 1088" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "0cd4632d6145564f6bb2f5c7be61100e" ]; then
    echo "0348: md5 $M != 0cd4632d6145564f6bb2f5c7be61100e" >&2
    exit 1
fi
echo "0348: patch fetched, $N bytes md5 $M"
