#!/bin/bash
# 0209: restore the trailing context line that was lost on upload.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
F="$DIR/0209-sweet-fb-dsi-cold.patch"
if [ -f "$F" ] && ! tail -n 1 "$F" | grep -q 'case 68'; then
  printf ' \t\tcase 68:\n' >> "$F"
fi
