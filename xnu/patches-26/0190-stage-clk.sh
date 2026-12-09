#!/bin/bash
# 0190: kick mode 20/21/22/23 - make the DISPCC clocks actually latch.
# 0189 m18 log: SWEET M18 pll=51 (7nm PLL locks) but fl=800200c1 never retires,
# start=0, and lc crawls at ~5.5k lines/s instead of ~140k -> pclk is still 25x
# slow. Root cause: 0189 (and the shim before it) wrote CMD_RCGR's update bit
# BEFORE CFG_RCGR, so source/divider never latched; the RCG kept running off
# bi_tcxo (19.2 MHz). cf. drivers/clk/qcom/clk-rcg2.c update_config().
# Mode 20: byte0/pclk0 CFG(src=1) -> CMD update -> poll, byte pre_div 0, pclk m/n/d 1/1/0.
# Mode 21: same, byte pre_div 1.
# Mode 22: same as 20 + byte1/pclk1 + byte0_div/byte0_intf gates.
# Mode 23: no clock writes at all, just dump the ABL state as a baseline.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0190-sweet-fb-clk.sh.patch"
cat > "$OUT" <<'B64EOF'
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
87GqzOK1zGPIP+emlvic+38eoeqzcS4AAA==
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0190: generated $OUT ($(wc -c < "$OUT") bytes)"
