#!/bin/bash
# 0188: kick mode 16/17 - flush+start with the tear check off.
# 0186/0187 evidence: mode 13's first CTL flush retired (fl0 read back 0) and one
# frame reached the panel; every later flush wedged at fl0=3. The INTF had
# TEAR_CHECK_EN=1 but no tear sync config, so the pipe stalled after one frame.
# Mode 16: TE off, AR off, flush VIG0|LM0|LM1|CTL|INTF1 + start every kick.
# Mode 17: same plus the DSC flush bit (LM->PP->DSC->INTF).
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0188-sweet-fb-note.sh.patch"
cat > "$OUT" <<'B64EOF'
H4sIAAAAAAACA+1XTW/bOBA9K79iECCAZMkxJTmOEidFEtfeBHWbYOO2h+7C0AdlE6YkQ5ITe9v9
7zskpcabFrGbQ0/WgRyK8x6/ZvjAZrMJfotlM1a23tE8pbzl50nr/pHScpD7CQ0WcUzzw3A+3zNN
E4ItfS8uoGm7Jx3LBVPWHoGLiz3QNC3IqT/rCvPfPVPTQr+gYHdO4atoaa0GENvzTiHJIvzvQsLS
RQHllEJJ/RzCKQ1nh3CTfncQXTHLixJ6oyHEfFFMJRM0IKcly2kEeswJNvwIAj+cATHATyPIUgSK
eYsu5I0k1dzHhXWBPtB8VfNwv6S5ooZHGk3Q1S/BhaZCsDmFovQ5p4IUfBj1ZcfNh9EApjhqmtVM
xSoNIczSmE0gzvJDGAhSE9F5qcaEGQtnlqDI4tiCyz9FfQiNlqQIp7gHyRfnqPN3V/5gaQkJR1u2
CnEW4yRh2fgxdx2dLMll/6RNjryPw6EFuuu07QWcneGGG/ANyNI9WRjdF6Ed8mroUU9BHbdN1qA2
8cjGUduvg5IjQsiroY4ate06G13taoILPADXGZdGHDTfxHfTVfESsHPlyemBiRtIToiFlWO7A6Mr
Al+GngiLBKOrOvAtaC49QeMqDhnQLc4wtkMMDZpuT+R4bUFEFNGoj6HXu+733sHtYPALLFfrLCp8
X0QThzyhbVvuia3QmNBjkUTjwfDj/fUmFlsGuco0/HQVrkQcfmV31uzjNdteb7i28eLZ40AqruU0
VRLGoCtnTid+uBpHwQTOwGkb1a2mPe81TYXUEg7nUKTzHOMo1hMLCvYPzdAy1ErkUvbFlQiz84Ml
XkJEVaIsSmmHouSynLPl+QHxlhAVTBl44Unjr3R/jVHNJw7G6KcuHCS2YG3FefR8a40f8D9x7G3j
+Cx+e78IuCLrgIb+kOEFzTiFOhmhYeBPFmGt0pItKS82DVLfk8YWjh3pWB2/9rSbi2SOscJKquNu
4mkmvPa5uR1mE33//nO/P4L3QvAOin10qPqlFtbaaP5PG49/0MYCc9yCOa+E8e19rxKngJWVKKFQ
sBRYUQvPp5s/CDTfwPC9KO/uRClwWIkMs6Qi1mSJv4KAyqbUtZ387ORnJz/bs5D2MxZMqt+qYY6z
E7SdoP1WQTveKGj44oto7C94eVpJGTnF9xJf1S+rKV4X8kGV0weWobiJF1r9hsPE+Q8BchegrQ4A
AA==
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0188: generated $OUT ($(wc -c < "$OUT") bytes)"
