#!/bin/sh
# 0333: download only. The patch lands next to this script as
# 0333-gpu-stage-pipeline.patch and is applied by build.sh's *.patch loop AFTER
# 0332 (alphabetical order). Do NOT git apply here: at *.sh time the sweet
# source files do not exist yet.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0333-gpu-stage-pipeline.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/GDvpVzUR5V" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0333: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "12641" ]; then
    echo "0333: fetched $N bytes, expected 12641" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "1927910b8135ae2a26960e912e50f7a0" ]; then
    echo "0333: md5 $M != 1927910b8135ae2a26960e912e50f7a0" >&2
    exit 1
fi
echo "0333: patch fetched, $N bytes md5 $M"
