#!/bin/sh
# 0349: camera persistent session arms the next slot at WM_DONE (proven cold
# sequence) with data at +CAM_HEADER_BYTES and end-of-session slot diagnostics.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0349-sweet-raphael-camera-session-wmdone.patch"
n=0
if [ -s "$OUT" ]; then
    echo "using checked-in patch $OUT"
else
    while [ $n -lt 8 ]; do
        if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
                "https://aka.doubaocdn.com/s/pIIiyXwUB9" -o "$OUT" && [ -s "$OUT" ]; then
            break
        fi
        n=$((n+1))
        echo "0349: fetch attempt $n failed, retrying" >&2
        sleep 5
    done
fi
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "7494" ]; then
    echo "0349: fetched $N bytes, expected 7494" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "f5ba485d9cad9d73136e388627b78296" ]; then
    echo "0349: md5 $M != f5ba485d9cad9d73136e388627b78296" >&2
    exit 1
fi
echo "0349: camera session WM_DONE patch fetched, $N bytes md5 $M"
