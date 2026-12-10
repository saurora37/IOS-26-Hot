#!/bin/bash
# 0191: kick mode 24/25/26/27 - dump the clock state every second.
# 0190 fixed the RCG order (CFG_RCGR, then CMD_RCGR bit0, then poll) and the
# m/n/d encoding (M=f->m, N=~(n-m), D=~n). On the handset p0c latched to 0x100
# (src=1, div=0) and m20/m22 dumps showed ABL left m/n/d = 0/0/0, but the
# "once" gate also swallowed the per-second dump, so lc was sampled once.
# This build keeps the bring-up once and prints MC every second: the lc delta
# is the only honest way to tell whether pclk moved at all.
# Mode 24: pclk m/n = 1/1 (parent passthrough).
# Mode 25: pclk m/n = 2/3.
# Mode 26: source back to bi_tcxo, divider untouched (control).
# Mode 27: no clock writes at all (ABL state).
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0191-sweet-fb-clk2.sh.patch"
cat > "$OUT" <<'B64EOF'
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
ixr5LAAA
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0191: generated $OUT ($(wc -c < "$OUT") bytes)"
