#!/bin/bash
# 0255: drop 0221's DB force-kick (PP_TOP=1 + CTL_START while autorefresh
# runs wedges CTL) and re-anchor 0240's probe before the dsiwatch if.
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
if 'SWEET DB' in s:
    added = [l for l in s.split('\n') if l.startswith('+') and not l.startswith('+++')]
    anchor = ' \tif (sweet_fb_dsiwatch != 0 && (count % 60) == 0) {'
    new = '--- a/iokit/Kernel/arm/SweetFramebuffer.cpp\n'
    new += '+++ b/iokit/Kernel/arm/SweetFramebuffer.cpp\n'
    new += '@@ -6390,1 +6390,' + str(len(added) + 1) + ' @@\n'
    new += '\n'.join(added) + '\n' + anchor + '\n'
    open(p2, 'w').write(new)
    print('0255: 0240 re-anchored, %d added lines' % len(added))
PY
