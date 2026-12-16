#!/bin/sh
# 0311c: download only. The patch lands next to this script as
# 0288-gran-write.patch and is applied by build.sh's *.patch loop AFTER
# 0003-0287 (alphabetical order). Do NOT git apply here: at *.sh time the
# sweet source files do not exist yet (xnu-46 failure), and cd elsewhere
# misapplies into the clone (xnu-45 failure).
set -e
DIR=$(cd "$(dirname "$0")" && pwd)
OUT="$DIR/0288-gran-write.patch"
n=0
while [ $n -lt 8 ]; do
    if curl -fsSL --retry 4 --retry-delay 3 --retry-all-errors --connect-timeout 15 \
            "https://aka.doubaocdn.com/s/fVi3ty0mGO" -o "$OUT" && [ -s "$OUT" ]; then
        break
    fi
    n=$((n+1))
    echo "0311c: fetch attempt $n failed, retrying" >&2
    sleep 5
done
N=$(wc -c < "$OUT" | tr -d ' ')
if [ "$N" != "67141" ]; then
    echo "0311c: fetched $N bytes, expected 67141" >&2
    exit 1
fi
M=$(md5sum "$OUT" | awk '{print $1}')
if [ "$M" != "9fd1a059019c297707e06aa0ce2b2028" ]; then
    echo "0311c: md5 $M != 9fd1a059019c297707e06aa0ce2b2028" >&2
    exit 1
fi
echo "0311c: patch fetched, $N bytes md5 $M"
