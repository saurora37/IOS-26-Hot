#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
# 0288a + 0289 + 0290 + 0291 + 0292 + 0293-v2 + 0294 + 0295 + 0296 + 0297 + 0298-v2 + 0299-v2 + 0301-v1
curl -fsSL --retry 3 -o /tmp/0301-v1.patch 'https://aka.doubaocdn.com/s/hB2MOAf1DD'
test "$(wc -c < /tmp/0301-v1.patch)" -eq 38815
git apply --verbose /tmp/0301-v1.patch
echo "0301-v1 applied: pwr step markers + TLMM 0x03000000 fix + rpmh ready/EBUSY retry + LCDB"
