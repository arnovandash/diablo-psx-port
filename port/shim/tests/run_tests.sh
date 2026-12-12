#!/usr/bin/env bash
# Run the host tests of the C layers: crunch/crc bit-exactness (python + cc) and the fiber TASKER (emcc + node).
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
OUT="${OUT:-$ROOT/build/tests}"
mkdir -p "$OUT"
"$ROOT/tools/build_c_objs.sh" >/dev/null
python3 -I "$HERE/crunch_oracle.py" | tail -1
python3 -I "$HERE/misc_oracle.py" | tail -1
cc -O1 -w -o "$OUT/test_gte" "$HERE/test_gte.c" "$ROOT/port/shim/asm/gte.c" "$ROOT/port/shim/asm/gte_emu.c" "$ROOT/port/shim/asm/ablock.c"
"$OUT/test_gte"
emcc -O1 -DDIABLO_PORT=1 -I"$ROOT" -I"$ROOT/recon" "$HERE/test_tasker.c" "$ROOT/build/libdiablo_game_c.a" \
    -sASYNCIFY -sSTACK_SIZE=1MB -sINITIAL_MEMORY=64MB -o "$OUT/test_tasker.js"
node "$OUT/test_tasker.js"
