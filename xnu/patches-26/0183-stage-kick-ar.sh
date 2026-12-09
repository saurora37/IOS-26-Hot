#!/bin/bash
# 0183: kick modes 7/8 - 7 = autorefresh only (no CTL write), 8 = hands-off
# control; both skip the kernel DSI re-init so ABL/shim state stays live.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0183-sweet-fb-kick-ar.patch"
cat > "$OUT" <<'B64EOF'
H4sIAGtcGWsC/62WbW/bNhDHXzuf4hogg1VJMyU7sezEQWLP7YIa6LD0AcNWGLJERYT1YFBUHG/td++RkmLXke1km16IEnm84/3450mmaYLbYumcidY7yhMatVwet26XlIo33I3pLA8Cyn/2FosjXddh9kzbqyswLcvpGmegq7YHV1dH0GiwAJqvMjll6mdsyilLmKD+NE08qsE/0qSxYxgGIHhOzzdsgtk0dBM/DYKpn8eLpnZ+ZNY4aDZzloi2PRVaMDMvg8/MF6GhTAGvrdFfKbsLhbHd/Xu6HK4EzTCGjhNbr4FYTrsPcerTDC4H0IU5pQsQIYWI3VO4Hk5aWchi+OX2BjLhCgqvW2quhPCYAC5zzrw5XEBXApDjz01A2f7rDL5JkN/Krer1jC5ulU3sx60KIoLIi6XEMUun3G/bTfJArsfEJoR8nExAB3y3nII7Ivl085aAeQlpziFYawLTZX9TAylw5mM7czPcbaRhVrmqAEv+GOC0CKA2SWVYmyJcXIB1psFXqCUEP+Hy3uCVa8UKd8WyOzLWHl575lq1c38LVyXn3VTOlXbAAZYp1UgpZyaKGbw0ETyNSr3UyuXVAJxKLwcQ6o3/jeG+aAch7pt8iKISa7ZkwgufwpAclIztTinj045hnZY63hHTJtZIxSQPllYUlVrQeLJPq8pU76rX2TwNvc6mS7XuxoxTd67y8FD50O1v1A83FymnAadZCGkSrQxI6D0eGZHmmOvow6SqGrWxz4bOOrbtPMb+scxE9M71VlN/dgeDAZCtOrPX5VC5xB5SiKCqHfrTtJzNtJ6IGfNKwWfZInJXsORY1sEV4EaVyitvyMungZtHol96I30FBoIoR0bLkCbquCw4vWdpnuEgBU4F49SXvqqdVPWrzLZQx5llWG0pjy7KoyPlIT8BXuhyiP+0bOdLkVzV0bO/lLpIBMQRPm/IaY1U1wurOJLlMllwNA+aMVY7rHkpPmnrT80xpmPDfHDygNmQopH3TKg79wYnxMFOT75G8v5Xcryevi1OQ3oxdtZoy8Ft1Lan19iNnmNXHtJDdj/Ih1yPXmY/JFWZqXC1d+LaoAR+phqXV8j0/4ZMfyYy/YUo9BehOLyOsfPSdeCJ1rStnyj58zRVZ7KJbFC6cVSa3LyfpHfN49vP4/EHmIzfXo/+6MNJdowmaPEd6XTtsD8KAAA=
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0183: generated $OUT ($(wc -c < "$OUT") bytes)"
