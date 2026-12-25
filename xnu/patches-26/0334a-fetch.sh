#!/bin/sh
# 0334: download only. The patch lands next to this script as
# 0334-stage-fixes.patch and is applied by build.sh's *.patch loop AFTER
# 0333 (alphabetical order).
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0334-stage-fixes.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/NMP2R8SWJR" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0334: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "4840" ]; then
    echo "0334: fetched $N bytes, expected 4840" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "ceeb89c53b94a1c266b386c404f90307" ]; then
    echo "0334: md5 $M != ceeb89c53b94a1c266b386c404f90307" >&2
    exit 1
fi
echo "0334: patch fetched, $N bytes md5 $M"
