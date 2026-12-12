#!/bin/bash
# Link all build/objs-cpp objects with a dummy main; undefined symbols tolerated and listed.
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; D="$ROOT/build/linktest"; mkdir -p "$D"
echo 'int main(){return 0;}' > "$D/main.cpp"
cd "$ROOT" && em++ -fsigned-char -Wl,--error-limit=0 -Wl,--unresolved-symbols=ignore-all build/objs-cpp/*.o "$D/main.cpp" -o "$D/t.js" -sERROR_ON_UNDEFINED_SYMBOLS=0 -sWARN_ON_UNDEFINED_SYMBOLS=1 > "$D/link.log" 2>&1
echo "exit $?"; grep -vE "INFO|^>>>|^$" "$D/link.log" | grep -E "warning|error" | grep -v "^em++: error" | cut -c1-200
