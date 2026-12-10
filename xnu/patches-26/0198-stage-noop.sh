#!/bin/bash
# 0198: kick mode 52-55 - how much of the bootloader display path survives?
# m52 nothing at all, m53 DCS 11/2B/51/29 only, m54 +INTF autorefresh, m55 +CTL
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0198-sweet-fb-noop.sh.patch"
cat > "$OUT" <<'B64EOF'
H4sIAEdUGmsC/+VXbU/jRhD+DL9iSnWSfXHwWwIJLy0BDhU1ak/lqlOFULSx13gV25vurgmU8t87
uxsnIYTr8RlL8Y5nnnl7Zjdx2u02EJ/xCVP+r1RUtPCJKP2rGaXqQpCSjusso2I3mU63W60WjL8T
e3IC7ajfC70QWmbt9eHkZLu1tZUQSaEbHSzleEXurMjdA3jUT1v+RwjCfu8Acj6Dsk5y4BmonMKY
c1VwklIBKZPTgjzAlKgcpGJFATMuJvJnEwF0hF4M5T44pFZc0ExQiXGq4sGDnFSpxJgZnF9d+p9/
+cs/+zJ00ZhQkJiTpkCaMJIXLIWsLoq2TASlFYyLmnrAduku8FoAn1VYBKsUemWaFQ9mOUtsriaK
KQ2Y7WJwOgRMCEzOC5cJqSpW3Rprwis10r1huZZgmNEmjkkE+OG78OmOigcoiELEmCjMKOhMcEV1
VxhZUFKCD5e/fbnARSfEtptAOtOUJaoWFCqKkSDB0jFOMvGwZ7RjdbyikHKqyxSILTAblfKgiVF2
IziGiiMWaycKCPYyrnGFgt9CwSq6hMYI1YzA+dkVhGHuR6e539VrH6nSBeiS6D1DSjBawssSyzXj
XQbpYBAdqmW7UpQIf3W8Y6bkEt016A6idfNZUcvcl4oIBR99g8IHxRJNJ9TTQ6NKciKgvI66ezdW
oY1lYeW6kuy2wjmzpe0OkzgouI7U52KUjUepZBOWTKCN295dInMizxOp4Xfw0zGEz00DsbCsOZ2p
YmGK56YfU5ohvXD19Xz0h0NcsMnLkvGRSOPIcWr03uuMsC7iui98vjrEg7tnbjOx7uaBeYwj/Xin
o9iyMnB+qKfu/LBu1VMsL7R1GaOpNFjYS12+rKYCY2VOiduL/UM5Sq5nAYDXzuch5AHgJjv+EPTu
ATm0QkEqaiXcmnNVYtadFXfLQ3AfDD71O0HQ+XM4xPKfa7s9o33NadDb5LT3Urt32jsNtHY+i63l
4OtyijwyRZ3AA+y0LBrM5e9DfuvsfJA7qHVXyLK7YkHWYlPi14BU+uDViYJHWGw9s0HV4ZqiOmzc
dWPPbel17+YQnpBS+vf1Dc5ikcpcj4BddT2IPNBiGHpaEaDDk/cCGPc96FpgdGqBK/e+vkfx666x
de3aHPv6fnGxGb5SUtTfUNJT03HGBR5AbCs4BAZHze7S3br4vbfyeB3cuIhptVbZNrPD3TaStEpH
JU+pxbKbXeVBI6ZLsXIXXOv5LRAYHY6PDYPNudJhU4q/Uk4Y4LVwfLLr01vPR/g+z8dALAdmv7ya
PH2dx2y6ML5Y0PscY+rWmHgzYDDozAHhK4DTBtALzBXWDfDNE4ze5wTxJ2zjCIMoDINvsR9E+Bpn
AE5Yw9GR/ln5t5H3VuR9lOfuuvG5NtxfgcSh+1qKs/Ua3jzY+J0N1hJk7//HUkMScnAP06IwS/6g
l6QwSsvUnKd7fFUzykTfDZsNYTrS+mvWWtsD2+CattsJlgy+IDCMNvl8m9ZNkZrd+grpm6c6Z/Q7
JrFpEGN8y58Y8Wkb5n+kwp7+I/Uf232PQuoNAAA=
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0198: generated $OUT ($(wc -c < "$OUT") bytes)"
