#!/bin/sh
# Build btpmem (userland GENI UART BT bring-up) for iOS 16 arm64.
set -e
cd "$(dirname "$0")"
mkdir -p out
../../work/userland/bin/ios-cc -O2 -Wall -Wextra -o out/btpmem btpmem.c
codesign -f -s - out/btpmem 2>/dev/null || true
ls -la out/btpmem
