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
# The index keeps the USA LBAs and sizes (the JP LUMP.BIN is 7 sectors longer; the tail is not read at boot).
JPSRC="${JP_DATA:-$ROOT/data/jp}"
python3 -I - "$SRC" "$DST" $KEEP <<'PY'
import json, os, shutil, sys
src, dst, keep = sys.argv[1], sys.argv[2], set(sys.argv[3:])
m = json.load(open(os.path.join(src, 'manifest.json')))
lines = ['@total %d 0 0' % m['total_sectors']]
for f in m['files']:
    # index every file (so CdSearchFile/LBA lookups work), stage only the kept ones
    lines.append('%s %d %d %d' % (f['name'], f['lba'], f['sector_count'], f['size_bytes']))
    if f['name'] in keep:
        d = os.path.join(dst, f['name'])
        if not os.path.exists(d):
            s = os.path.join(src, f['path'])
            try: os.link(s, d)
            except OSError: shutil.copyfile(s, d)
shutil.copyfile(os.path.join(src, 'system_sectors.bin'), os.path.join(dst, 'SYSTEM_SECTORS'))
open(os.path.join(dst, 'vcd.idx'), 'w').write('\n'.join(lines) + '\n')
print('staged', len(keep), 'files ->', dst)
PY
if [ -f "$JPSRC/files/LUMP.BIN" ] && [ -f "$JPSRC/files/LUMP.DIR" ]; then
    for f in LUMP.BIN LUMP.DIR; do rm -f "$DST/$f"; cp "$JPSRC/files/$f" "$DST/$f"; done
    echo "using Japanese LUMP from $JPSRC"
fi
du -shL "$DST"
