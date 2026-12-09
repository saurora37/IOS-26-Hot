#!/bin/bash
# 0187: kick mode 14/15 - isolate the push mechanism.
# 0186 mode 13 log: the first INTF cmd-mode trigger did reach the panel (console
# text appeared) but nothing followed, while TEAR_CHECK_EN=1 had no TE sync
# config and CTL flush never retired (fl0 stuck at 3).
# Mode 14: tear check off, push with INTF_CMD_MODE_TRIG=1 once per kick.
# Mode 15: tear check off, push with the one-shot autorefresh bit instead.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0187-sweet-fb-trigger.sh.patch"
cat > "$OUT" <<'B64EOF'
H4sIAAAAAAACA+1XW0/bMBR+Dr/iCAmpaVLqXFrKbQKqVkMwmAbTHrapShOntZrEle3Qsst/37GT
ChjaoDxtEnmonePvfOfEPpe61WpB1GZ8xlT7jIqCZu1I5O2rBaVqKKKcjss0pWI7ns83HMeB8TOx
R0fQ8oJO6AbgmHEnhKOjDbAsayxoNNvX058bjmXFkaTghXvwXb9Z7SYQr7ezB/NSToEXFFJNDXMq
QNKYFwksmJqCmlI4vbgeQpwnrZwnFJRgkwmieJHdbhsuaMIFh/71OaQZsrWlioRyoeCgaCQgntJ4
Bi0w2l4AcsoXNDHMN1TcQsqEVCuiFXvCEsAPiCsP5hHuAjTQLckzdIEule3qlQKtqCkrJpDyLNO8
29BsG7J4irbzz36n+3XfCFihIM9wbt6k3s5RnjM+WojAb5AlOR7shqTT+3h+7kIj8EOvhIMD8Lo2
/ACyDHZLe/+vql3yYtVOv1L1g5DcU/VIjzxpNXyZKukQQl6s6ldWw8B/EurVDpZ4AIE/UnY6br1J
309v5d8Uuyc94x44uIFkl7g4+F4wtPd17FYBkXKRR2p14M+gOe5pmqDiMAHfzhjGfoyhgbH0bCK/
F2oiUhFdD44/QP/toH8Gl8PhGiwn91mQg6fpGh9T+eBV2jqDV7lTU7AUGhVNRidRfDtKxhM4AD+0
6xpg/b7qONWBWHkGhyCLucAjSxu5C5J9oxxntlsBAJ9NXUBgdri1xLwnetAOHG6RHgpyVU0iUQti
DcjM75wtK2EiWY2KZ2bypdi8Z6ByLx2PEDdj8czVdh6tmz0SyZ/2yF5PYZesp4BnuKaF4/6aCicP
XGo2bngWKYZlcJVQ0LRRiAWzWacWW9JMPmVkVevsZwC7Blinq3V3LmU+x/BkijYwPzFM8myFOb08
55PG5tWnweAa3um+syU3EVCvm5a0alHOgxbVedSiJOapC+NSVb1AN6yY51RiBvPcyDD6W9hWFESl
4oKmgiJmzNRrM3htBv9XM0CJfry7noAemdB+reqvVf0fq+qdJ6s63j4SmkZlpvbqek72zM2huirA
Qv+FN1Vd0BvGS2niXVDFBF4RMOR/AX1VLYI5DQAA
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0187: generated $OUT ($(wc -c < "$OUT") bytes)"
