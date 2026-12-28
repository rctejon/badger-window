#!/bin/bash
# Writes no-length.c and no-hash.c: protocol.c with exactly one check line taken out.
set -euo pipefail
src=$(cd "$(dirname "$0")/.." && pwd)/protocol.c
for check in length hash; do
  [ "$(grep -c "CHECK $check:" "$src")" = 1 ] || { echo "protocol.c: marker for $check not found once" >&2; exit 1; }
  sed "/CHECK $check:/d" "$src" > "$1/no-$check.c"
done
