#!/usr/bin/env bash
# Native test of the staged virtual CD layout (needs data/ and a staged build-web/game/stage).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
STAGE="${1:-$ROOT/build-web/game/stage}"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
cc -O1 -DVCD_ROOT="\"$STAGE/\"" -o "$T/t" "$ROOT/platform/vcd/test_layout.c" "$ROOT/platform/vcd/vcd.c"
"$T/t" "$STAGE" "$ROOT/data/jp/files/LUMP.BIN" "$ROOT/data/jp/files/LUMP.DIR"
