#!/bin/bash
# 0190: kick mode 20/21/22/23 - make the DISPCC clocks actually latch.
# 0189 m18 log: SWEET M18 pll=51 (7nm PLL locks) but fl=800200c1 never retires,
# start=0, and lc crawls at ~5.5k lines/s instead of ~140k -> pclk is still 25x
# slow. Root cause: 0189 (and the shim before it) wrote CMD_RCGR's update bit
# BEFORE CFG_RCGR, so source/divider never latched; the RCG kept running off
# bi_tcxo (19.2 MHz). cf. drivers/clk/qcom/clk-rcg2.c update_config().
# Note: clk-rcg2 stores m/n/d inverted (M=f->m, N=~(n-m), D=~n), so the first
# cut of this patch (M=1,N=1,D=0) would have asked the hw for n=255. Fixed here.
# Mode 20: move byte0/pclk0 source to the phy pll, keep the ABL divider.
# Mode 21: same + pclk m/n = 2/3 (dual edge).
# Mode 22: same + pclk m/n = 1/1.
# Mode 23: no clock writes at all, just dump the ABL state as a baseline.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0190-sweet-fb-clk.sh.patch"
cat > "$OUT" <<'B64EOF'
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
rf8H0BZkPQ8uAAA=
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0190: generated $OUT ($(wc -c < "$OUT") bytes)"
