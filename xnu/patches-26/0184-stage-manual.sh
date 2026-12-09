#!/bin/bash
# 0184: kick mode 9 - manual command-mode push (autorefresh off, then CTL flush+start
# once per kick), so a new frame actually reaches the panel instead of autorefresh
# re-sending the latched one.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0184-sweet-fb-manual.patch"
cat > "$OUT" <<'B64EOF'
H4sIAAAAAAACA5WRX0/CMBTFn8enOI/ANtcNNDiCQY0aIybGf6+ksNusoVuXrhOIX94Op49En9rm9ndOzj1hGIJHUm+kjR7IlKQiboroZUtkbw0vaNUIQeZkXVU93/ex+uPf+RxhnJwlwRj+4YxjzOc9eN6a14RJ6nnRECyejFLkvMzqUAuBtS6t0SpAqZHJulJ8j62RlsAtuFIYRq2EtzLEN9Oe36md/6qNUxS8bLhyUoW7ZWGhM0LV1Dlc0MZqQ8KQezm7AEK5gV9bbiwqMtjI9ab1cMJe3cZaFoXUy60ZJX22Y5c3Z1cTxt4WC/hgu+RqHLiDDaat++Vzq/kPenKg42/69Qa6PAqzUxaPHRyg38jSjpKlHYhVeCGe8n09mB4BE7eYA8h2I+fW2h2C4/3+jkWLR3bc1+HXHR53+PXrAt9b68iuENdNRoI3yqZdISx1udS+M9zmVMLmrhBDH1I3tRsSDFlpKPspVwr0hWKYzcAG+Ox9AZsm7K2jAgAA
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0184: generated $OUT ($(wc -c < "$OUT") bytes)"
