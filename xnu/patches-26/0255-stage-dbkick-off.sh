#!/bin/bash
# 0255: remove 0221's DB force-kick block from the patch before it is applied.
# The block writes PP_TOP=1 + CTL_START while INTF autorefresh is live, which
# wedges CTL (shim/sde.c: never kick while autorefresh runs).
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
F="$DIR/0221-sweet-fb-autorefresh.patch"
python3 - "$F" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
if 'if (count <= 300)' not in s:
    print('0255: 0221 already clean')
    sys.exit(0)
out = []
skip = False
for ln in s.split('\n'):
    if ln.startswith('+\t\tif (count <= 300) {'):
        skip = True
    if skip:
        if ln.startswith('+\t\t}'):
            skip = False
        continue
    out.append(ln)
s2 = '\n'.join(out).replace('@@ -688,1 +688,26 @@', '@@ -688,1 +688,13 @@')
open(p, 'w').write(s2)
print('0255: 0221 force block removed')
PY
