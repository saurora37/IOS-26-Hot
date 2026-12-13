#!/bin/bash
# 0255: drop 0221's DB force-kick (PP_TOP=1 + CTL_START while autorefresh
# runs wedges CTL) and trim 0240's tail context so it still applies.
set -e
D="$(cd "$(dirname "$0")" && pwd)"
python3 - "$D" <<'PY'
import os, sys
d = sys.argv[1]

p1 = os.path.join(d, '0221-sweet-fb-autorefresh.patch')
s = open(p1).read()
if 'if (count <= 300)' in s:
    out, skip = [], False
    for ln in s.split('\n'):
        if ln.startswith('+\t\tif (count <= 300) {'):
            skip = True
        if skip:
            if ln.startswith('+\t\t}'):
                skip = False
            continue
        out.append(ln)
    s = '\n'.join(out).replace('@@ -688,1 +688,26 @@', '@@ -688,1 +688,13 @@')
    open(p1, 'w').write(s)
    print('0255: 0221 force block removed')

p2 = os.path.join(d, '0240-sweet-fb-va-cross-check.patch')
s = open(p2).read()
if '\n \t\tif (count <= 300) {' in s:
    s = '\n'.join(l for l in s.split('\n') if l != ' \t\tif (count <= 300) {')
    s = s.replace('@@ -689,9 +689,46 @@', '@@ -689,8 +689,45 @@')
    open(p2, 'w').write(s)
    print('0255: 0240 tail context trimmed')
PY
