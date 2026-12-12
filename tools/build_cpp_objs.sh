#!/bin/bash
# Quick non-CMake build of the game C++ TUs to build/objs-cpp/ with em++ (wasm32).
# usage: tools/build_cpp_objs.sh [-k] [file.cpp ...]   (-k: keep going; default always keeps going)
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/build/objs-cpp"
mkdir -p "$OUT"
FLAGS=(-std=gnu++98 -fsigned-char -w -Wno-error=return-mismatch -DDIABLO_PORT=1
  -I "$ROOT/port/include" -I "$ROOT/recon" -I "$ROOT/recon/psxsrc" -I "$ROOT/recon/source" -I "$ROOT/recon/glibdev"
  -include "$ROOT/port/include/port_prelude.h")
cd "$ROOT"
if [ $# -gt 0 ]; then FILES=("$@"); else FILES=(recon/source/*.cpp recon/psxsrc/*.cpp); fi
fail=0
for f in "${FILES[@]}"; do
  o="$OUT/$(echo "${f#recon/}" | tr '/' '_' ).o"
  em++ "${FLAGS[@]}" -c "$f" -o "$o" 2> "$OUT/$(basename "$f").log" || { echo "FAIL $f"; fail=$((fail+1)); }
done
echo "failures: $fail"
