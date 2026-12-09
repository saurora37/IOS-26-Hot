#!/bin/bash
# 0185: kick mode 10/11 - a real DPU commit.
# The CTL flush mask has been wrong since 0172: 0x3 is VIG0|VIG1, NOT "CTL+LM0".
# sde_hw_ctl.c: VIG0=bit0, LM0=bit6, LM1=bit7, INTF1=bit31 (+CTL_INTF_FLUSH bit0).
# Mode 10 pins VIG0 at 0x9C000000 (where the painter's mapping lives); mode 11
# uses fb->fPhys, which the log shows drifting to 0x9D000000.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0185-sweet-fb-pinsrc.patch"
cat > "$OUT" <<'B64EOF'
H4sIAAAAAAACA6VVbVPaQBD+jL9ixxk7CQG58CaCtArV6hRbR7F+aDuZkFzghrwwl4tArf+9e5eA
iIo6zYdkc7fPc3u7z94Vi0WwSywaM1H6SnlI/ZLNg9LVlFJxwu2ADhLPo3zXmUy2DMOAwRt9Dw+h
aJb3aoUGGOpbrcHh4Rbkco4dU9hv5nKlPBCzUW1CYIeJ7YMTBWi5xSByKUySeAQYWiIiTj1O8S/y
vAJ4Pk4YsbC5gAnlMGbOGPIlSZyLZSBWELDImvJKWSMzcnRc7zQIue71wAAyK3eqBfwQvSVXP7qU
nO9ANxTaTNH9Y4jCjWBSI2YVwQXQEhaKStkSujcofvQuRvNYb20AljExCkhmFVxNLqc2Dj/OvpBS
75xsXhfh3QxuZvBuvwdp1jLkgFN73NoysoKYpJkVpNbESnBOHQGfL65VVZgoQBwl3MG6sDCkLtgC
ufe7RD2ScsljNuHugSlGVaxTtGGZhAyZW6QHd9l6PBBzBwFauk9vYLkxUyVvtzFkHT6thJFA87lE
p4TOyOYQ/DT3y7/TAfSDQK6m/l6qnyp+QbkAPtoa/yllw5GAgwMw6zr8fTJ/w1wxgg8Y5Ak+ia63
Nq5WflYtl9G0Mxc0fgWcSQ0TtsnxTe1g/E87qOR6oHk+kVXCIt2pMekUu9QaTS1H+LtOU4kZBkyQ
AkhJo1WXlimtvQKcfeufKLtiLnhf1PtDVKZJVqJC2VuSxzrpXV+dNjPOBZvnS22ZiSwgUfVL7fqK
vbdiV8wsta+1ree/6rixQSX0fpnJlMOnQ9uZW+5gCAdQri7Tuj5rGNnSgdxdHE44qsnTApQG+0Mj
tPRU0ErR27JPYdzemWHQJP3IdyyU7ci3r94TNmvvkMYMbtkwNSbYXaklV1DWr3B7hXy9a2VisDor
OeHuevL0J/hnHLtvcXwkVnLUfSegQ1YBee028m3BfArLsymv4yBz8ZseNmxG/fjV8LNOXSV/5tR6
X6yE6I8FJ3OeBBPUHBNUw5xj+YOlKM++96Khtn11c3zch3M8+mEn3kaHbD5V3sMFcS8vDJd6duKL
xS2BmCj059m1NB3REMQIrwdOb1mUxDhJgVPBOF4WKOh/D60UamcIAAA=
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0185: generated $OUT ($(wc -c < "$OUT") bytes)"
