#!/bin/bash
# Compile the generated layout-check TUs (see gen_layout_checks.py); prints failing headers/asserts.
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; D="$ROOT/build/layout-checks"
python3 "$ROOT/tools/gen_layout_checks.py" "$D" || exit 1
for f in "$D"/chk_*.cpp; do
  em++ -std=gnu++98 -fsyntax-only -fsigned-char -w -DDIABLO_PORT=1 -I "$ROOT/port/include" -I "$ROOT/recon" -I "$ROOT/recon/psxsrc" -I "$ROOT/recon/source" -I "$ROOT/recon/glibdev" -include "$ROOT/port/include/port_prelude.h" "$f" > "$f.log" 2>&1 || echo "FAIL $(basename $f): $(grep -m1 -E 'error' $f.log | cut -c1-200)"
done
