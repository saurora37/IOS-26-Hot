#!/bin/bash
# 0182: per-frame re-init-lite of the DSI cmd-mode path (MDP stream regs + INTF
# re-arm) so every kick looks like the one push that is known to drain.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0182-sweet-fb-kick-lite.patch"
cat > "$OUT" <<'B64EOF'
H4sICItPGWsCAzAxODIucGF0Y2gAtVZdb9owFH2GX3GFVIk0yXBCYIGWCZrCVo1t1VpUTZoUheCARb7kOIVu63+fnUBLaekSTc0Ddsg5x8c39/pGVVVwGiRaEtb4jGmI/YZDg8bVCmM2ok6Ap6nnYfrOjeOqLMswLYjt90HVdM1U2iBnY9OEfr8KlUolEXg7CEhkr2hTr6M1GgzbZyZCk/EYZEBr3TQUPiDp5DAB6UgzOUEAmxvglGJneVKVKxXXSTAY3UqlcQwUqyQkTPUJw11xx03D+dUFfDm/5MtdfL0eAb7F9A48sQk4bjwotLoP03Y2fdlLx0CP5lHLVKBeT0nImrrNJG+qfvC+R6uzO4YTjtAmEpyegtaGP8J6ZyKdFFVuo7dSblnPlT9hMl+wXFHiknuPb8iMLUp4N956BQNlSdPW+J+oXYKXJxu/mpZuvcZ7kqSok62na81Rcc7A3OarXKYStOKEs4xgouzS0g2ReFDPyd7UniVkSdwlfOgBD/vvDCAK5fISAcMOVd0FdpcK3Dp+yhMrIJRGlIRzSGbYXqzsOLYTzNLYZth2o9Aj803NHDD4XtsNN9qGO/OYZrlqtrZGCylkQRyNRqgESRO181L6ldDQD2nkxVdC6MlbLWTf+n/7mjiYjMljvRllPCPr8OZbxYR2N31ftGQKVMB+L3gVaO0ZOVQarYfSKHCGdIzne9t0I96YZthzUp91RZFxp6gLUejzduOnyQJWCxwCW2CIKb4lUZrwh5i3KUYononCgo1Jz0fQ6wESvqBSJBbCT96Im5qi6aITt5tiIjrxTmv18dxx7+zZdC7LeScNfOhBEsa87JlXDxRIyC8c8ZmkVFX+HPhV4wtpsOwdrflOUD6I34Rlv9TtHSFzDQ7NR3Gy8Ac/w5qShWcrof9bwnPFre9u6bCh7782RagosBMXOtuPi7RPfwFnFcG1kGbkOPU13P7pXA5vGtImp4oR0MCSlDL4MyQ9+coSwUyDmCcU/1qq82Dydx/4G8jFt3E0r9eubobDaxgPPw6sH104SmockiPuq38BlxIna1AKAAA=
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0182: generated $OUT ($(wc -c < "$OUT") bytes)"
