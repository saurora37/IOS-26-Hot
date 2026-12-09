#!/bin/bash
# 0186: kick mode 12/13 - the two things 0185 did not try.
# Mode 12: add CTL's own flush bit (BIT17 = CTL_FLUSH_MASK_CTL in sde_hw_ctl.c,
#          set on every mixer update) and drop the fl0==0 gate so the flush is
#          re-issued every kick; 0185's log showed fl0 stuck at 0x800000c1.
# Mode 13: replay the shim frame stage verbatim - DSI cmd stream (3240 B/line),
#          INTF cmd_mode_trig/panel_format/tear/AR one shot, flush 0x3, start.
#          That is the sequence that actually lit this panel once.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0186-sweet-fb-ctlbit.sh.patch"
cat > "$OUT" <<'B64EOF'
H4sIAAAAAAACA+1X23LiRhB9lr+iy1VOSVxHErAY2ymDA7WuxUnKsLUPSUolpBFMoQsrjQxkN/+e
nhmxxpdwceXRetC0Rn26R9N95kC1WgW3zpI54/VPNI1pWHfTqD5aUsoHqRvRSR4ENK15i8VJuVyG
yYG+19dQNW2zVbGhLMc2gevrE9A0bZJSd34hzH9OyprmuRkF0+rAN/Gk1UtAzHarI+5NKMPNeAjJ
MoYgzLMZTBgHvXc7Nj9UxBtnMPw8+ujcdUefHHw0ajIElApv+kDTNcyZN69AnOAkganLaQWyBJYU
PDeGpcu9GWDUlHKW0hqU6jJGzmJuWw5HEFyBbuZweQnEgO8bu7Vlf9iyze0H2zQuZDhv5qYQ/WE1
W3+pCQwPUYi2fMrEFjpRxBJnmdqWTlak2ydNQsjn4bCiPgovXd8sywgm1Z+Dj5RNZ1xmVct59v4L
8/kMfgKyGuCVG8Vi/iub1RDZ4FmQ+2TZW3Oa7QGbr4J/n613Alu9tvxGLDRZWb1GBQdiXIgu6N5D
EgSbehyAbku0qdDjPiTxTjCxyCPYNMkWWHTW7a/jgWqvDgjb3BfMbMsNCMKdG4V+N9JPJSuyQcbd
lG8ysAB0hQ7p1PXWjj+ZwiVYDaPgiPb8bbmscmqR6NYsXqRYhUCPsNPZ3zRBy1BdJNvoVBAM5ldn
K0EJNYh7xqXtiXso7wu2ujojbTSwjsriKZsqK4i4MtxUjX7GiglvLo0/49OttGrRwcRBP8VJzF6B
rX1K/ef7abzAv+J4c4jjk14h3ZsjAT2yDSjpD0nochZS+HFQlAycZD6OqvPZiobZFuYVZhy3hHbj
yDWfk+MAyL+9gPMGaR5UGHRsSceCDtpj+fNogZRgnOpYfuzRaEMZ7fa3YTLVT0df+v0x3AlROMtO
0aF4L/Viox/lJ/phv9CPlC5Cdw18RiGbsQgCoVCCaFMKqAsTLF+EPPNpzatjR9Y8oyKdk5huVCSj
X3MaexTnXY5dzXM3DNcQolzwGctg4aIGduCX0S14kY+xcWURbqU4LyRRXspJ5gk5sa1GoRby3CYr
+zx/u1BsaoJc8oozZTS+73fvCIri/bADmI5Arx6ymO48xUTNyGuBTBloH7apTjbdshtk6+tM0ib5
rkNRpG28DfpDI98ELQSvYVt7Xf8HeUM+imPfMu2BkhnZPuIYPVzkSLctYtgqgGxpR5TV8WLu0PiI
QE/UErvXiRKfOqJp3yq5nGLrJkesodB7nBGX+Sj7saBswg9UXLUdAqt4Ln/67YO+i/C7CL+L8CEi
bO8VYfwn59PAzUPeKeSXdJDEqJSKi8sZnkxCWhcpfWBJnkmGqz9cvuDbv1V8CeGFDgAA
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0186: generated $OUT ($(wc -c < "$OUT") bytes)"
