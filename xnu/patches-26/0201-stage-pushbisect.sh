#!/bin/bash
# 0201: kick mode 64-67 - bisect push path (autorefresh-only vs CTL+0x094 vs tear-off)
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0201-sweet-fb-pushbisect.sh.patch"
cat > "$OUT" <<'B64EOF'
H4sIAGB0GmsC/41Va2+bSBT97PyKu1mlggD14AdxnLiNkzRStN6mSlxVq6qyxjAUZF5iwEl26/++
d2bAYNeV6g/McB9nzj33MrYsC2g3TFdh0f2L5QmLujSPu0/PjBV3OY3ZsvR9lr91s+zIMAxY/mbs
1RVYvfORbdpgyHU4hKurI6PTcSln4AzGzX7Y2jut/dkY/hNvne4pkB6xxxA7BLKSB8yDm/kMeEHz
wiAv5Hxg0LJIc+bnjAewLAvpf5pPH+eQsDXLJQ6cAmeRb7kRozli0MQDXxAHNy2TQuC9otkG6x0k
aeWKmF9AETD4+/bT2xrmOuTMVWbBBzJaBEC/0zDhypomDIKQI6fQpRHw0nUZ56ARe9SH+MysgZ6D
NGIWd3PGElhGJdPRFLoBlByZ3H+c30G7soePs3/GdW7sDGDSdltpEr2ChtRF9X6EzLpSI1OUI3XS
Ab7mLIuQVcGQyLcGbLgLBgbcPt2rrC2mRNObHAdz9s7CPJVjAM1NkFqLQhY388eZ0CaBLI0iWIaF
TRqkM0TiQm/KJa7ooSy/EPluwNwVpL6PCr5MRxNbh9OuTMYzi9CFENtXZhfS5AaYEX/tDZ1vyiCc
cdTsUQ8PG9QY1ni4hhtd42KYF/5y4fFwFeKZFs6q3kRiW26KSISv4d0EersuUbZ0TSaAFH/8OBAm
6nnAQuq4fssnhLkVo7OP/6fH/BDtT19uF48a1UHxjOMwXeRev6dpJeY7gwWWQHX9p5wvGjVhvZP2
nO+nmSBf+z3xuq5QQpT8jzLTq0+xU2ZIzlasOgoa2z394FyPzsnn2czE7vfs/p1+MGQ6kiG1Bu8x
2C5hjEu/PJgxnQ4qUPuw/7r2j4j82TXOZku/Ok2Hg1waZBFbd2An+Hxg26o2pf+OEduMGENCyhaM
GpOtaC0s0quxDpckLjpFTENlLi+BiAOqvdPan7X2dvulb+u/wL3ZO3fT5isvh52i0bKX4KnZJIf0
qkr10xwVl0FQwCUMxWoYW7/MOijjm201RMdwqA6zL2CZM7q6gE2FoIYYP9CFxyL6qtnY9rriTauw
WHynPMlyHGpfi03g4b8sxZ1eXb/4O/40g9Xk5AXvKvkciScvxDP2MrFErngihFgEp8mJd9wA7F8Y
OzNSz6e+Z1Wz16LR8taN0vemTXXjJ6Rr8kukrbTquqskagiXcYa3QFgwjZiA8sRRFXL/MEu/a8cn
/BiNlU31QGw3R1D/Q5Px0f9YwTBiQQgAAA==
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0201: generated $OUT ($(wc -c < "$OUT") bytes)"
