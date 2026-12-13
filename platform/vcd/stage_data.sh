#!/usr/bin/env bash
# Stage extracted disc data for the web build (Emscripten --preload-file maps this dir to /cd).
# Usage: platform/vcd/stage_data.sh [data/usa] [stage dir]
# Stages the big files used for the title-screen bring-up (LUMP.BIN, STREAM1.BIN, small files, three .MOV), the
# system sectors and vcd.idx (name, LBA, sector count, size). Symlinks are not followed by the packager, so files
# are hard-linked or copied. Data is the user's own and must never be committed (data/ and build-web/ are gitignored).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SRC="${1:-$ROOT/data/usa}"
DST="${2:-$ROOT/build-web/game/stage}"
KEEP="${VCD_FILES:-LUMP.BIN LUMP.DIR STREAM1.BIN STREAM1.DIR STREAM2.DIR STREAM3.DIR STREAM4.DIR BOOTLOGO.DAT BOOTLOGO.HDR LEGAL.GFX LOADING.GFX PIRACY.GFX LICENSEA.DAT SYSTEM.CNF SLUS_006.19 DIABPSX.BIN BLIZZARD.MOV EACLOGO.MOV DIABLO1.MOV}"
mkdir -p "$DST"
# The code is the Japanese build: its font/UI layout needs the Japanese LUMP (the USA LUMP renders garbled text).
# Extract once:  python3 tools/extract_disc.py --only LUMP.BIN LUMP.DIR "<JP .bin>" data/jp
# stage_layout.py gives the virtual disc its own consistent layout (JP LUMP.BIN is 7 sectors longer than the USA one,
# so it is relocated; ISO directory, vcd.idx and file sizes agree). Test: platform/vcd/test_layout.sh
JPSRC="${JP_DATA:-$ROOT/data/jp}"
python3 -I "$ROOT/platform/vcd/stage_layout.py" "$SRC" "$DST" "$JPSRC" $KEEP
du -shL "$DST"
