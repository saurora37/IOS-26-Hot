#!/bin/bash
set -euo pipefail
# NOTE: build.sh invokes this with cwd = dxb/xnu (the xnu source root).
# Do NOT cd here - a previous version cd'd into $(dirname $0) and applied
# the patch into the patches clone instead of the source tree (xnu-45 bug).
curl -fsSL --retry 3 -o /tmp/0301-v1.patch 'https://aka.doubaocdn.com/s/hB2MOAf1DD'
test "$(wc -c < /tmp/0301-v1.patch)" -eq 38815
git apply --verbose /tmp/0301-v1.patch
echo "0301-v1 applied: pwr step markers + TLMM 0x03000000 fix + rpmh ready/EBUSY retry + LCDB"
