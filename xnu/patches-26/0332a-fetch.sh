#!/bin/sh
# 0332: download only. The patch lands next to this script as
# 0332-gpu-present-staging.patch and is applied by build.sh's *.patch loop AFTER
# 0331 (alphabetical order). Do NOT git apply here: at *.sh time the sweet
# source files do not exist yet.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0332-gpu-present-staging.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/oh1CIlosgq" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0332: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "10235" ]; then
    echo "0332: fetched $N bytes, expected 10235" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "7e5ecad46c3e37e94218dffc6938d1d4" ]; then
    echo "0332: md5 $M != 7e5ecad46c3e37e94218dffc6938d1d4" >&2
    exit 1
fi
echo "0332: patch fetched, $N bytes md5 $M"
