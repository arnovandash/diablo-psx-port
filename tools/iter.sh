#!/usr/bin/env bash
# build + run + summarize: tools/iter.sh <runname> [seconds] [pause_at]
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; S=/private/tmp/claude-501/s/603009115292/scratchpad; R=$S/$1
emmake make -C "$ROOT/build-web" -j10 diablo_game 2>&1 | grep -E "error|warning: undefined|mismatch" | head -20
PAUSE_AT="${3:-}" node "$ROOT/tools/browse.mjs" http://localhost:8080/game/index.html "$R" "${2:-10}" 2>&1 | tail -1
pkill -f "brave-prof-"
python3 - "$R/console.log" <<'PY'
import sys,re
for l in open(sys.argv[1]):
    l=l.rstrip('\n')
    if not l.strip(): continue
    if 'EXCEPTION' in l: print(l[:3500].replace('\\n','\n')); continue
    print(l[:220])
PY
