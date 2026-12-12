#!/usr/bin/env bash
# tools/build_c_objs.sh -- compile the C layers of the Diablo PSX port for wasm32 without CMake.
#
#   recon/glibdev/**/*.c   GLIB (GAL, TASKER, GSYS, GDEBUG, ...)
#   recon/eaclib/*.c       EA library (async IO, CD, memory manager, ...)
#   port/shim/**/*.c       replacements for the hand assembly (GTE, crunch, ...), hardware stubs, gccrt,
#                          ddx_posix, the TASKER fiber backend   (port/shim/tests/ is not compiled)
#
# Objects land in build/objs-c/ (override: OUT=dir), plus build/libdiablo_game_c.a (AR_OUT).
# Environment: EMCC (default emcc), EMAR (default emar), CFLAGS_EXTRA (e.g.
# "-DPORT_WORK_RAM_BYTES=8388608 -DTSK_PORT_STACK_SCALE=8"), JOBS (parallel compiles, default 8).
# Final link must use -sASYNCIFY (TASKER fibers, see port/shim/tasker_fiber.h).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export ROOT
export EMCC="${EMCC:-emcc}"
EMAR="${EMAR:-emar}"
export OUT="${OUT:-$ROOT/build/objs-c}"
AR_OUT="${AR_OUT:-$ROOT/build/libdiablo_game_c.a}"
JOBS="${JOBS:-8}"
export CFLAGS_EXTRA="${CFLAGS_EXTRA:-}"
mkdir -p "$OUT"
rm -f "$OUT"/*.o

# one translation unit; arg: "kind:path" with kind = recon (decompiled C, warnings off) or shim
compile_one() {
    local kind="${1%%:*}" src="${1#*:}" rel obj std
    rel="${src#"$ROOT"/}"
    obj="$OUT/$(echo "${rel%.c}" | tr '/' '_').o"
    if [ "$kind" = recon ]; then std=(-std=gnu89 -w); else std=(-std=gnu99 -Wall -Wno-unused-function); fi
    # shellcheck disable=SC2086
    "$EMCC" -O2 -DDIABLO_PORT=1 -include "$ROOT/port/include/port_c.h" \
        -I"$ROOT" -I"$ROOT/recon" -I"$ROOT/recon/psxsrc" -I"$ROOT/recon/glibdev" \
        -I"$ROOT/recon/glibdev/source" -I"$ROOT/recon/eaclib" -I"$ROOT/port/shim" \
        -I"$ROOT/third_party/PsyCross/include" -I"$ROOT/third_party/PsyCross/include/psx" \
        $CFLAGS_EXTRA "${std[@]}" -c "$src" -o "$obj"
}
export -f compile_one

{
    find "$ROOT/recon/glibdev" "$ROOT/recon/eaclib" -name '*.c' | sort | sed 's/^/recon:/'
    find "$ROOT/port/shim" -name '*.c' -not -path '*/tests/*' | sort | sed 's/^/shim:/'
} | xargs -P "$JOBS" -I{} bash -c 'compile_one "$1"' _ {}

mkdir -p "$(dirname "$AR_OUT")"
rm -f "$AR_OUT"
"$EMAR" rcs "$AR_OUT" "$OUT"/*.o
echo "built $(ls "$OUT"/*.o | wc -l | tr -d ' ') objects in $OUT, archive $AR_OUT"
echo "link with -sASYNCIFY"
