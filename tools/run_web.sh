#!/usr/bin/env bash
# Build the web game and capture screenshots/console from headless Brave.
# Usage: tools/run_web.sh <outdir> <t1,t2,...> [PAUSE_AT list]   (starts tools/serve.sh if :8080 is not up)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$1"; TIMES="${2:-15}"
emmake make -C "$ROOT/build-web" -j10 diablo_game 2>&1 | grep -E "error|undefined symbol|signature mismatch" | head -30 || true
curl -s -o /dev/null localhost:8080/game/index.html || { (nohup "$ROOT/tools/serve.sh" >/dev/null 2>&1 &); sleep 1; }
PAUSE_AT="${3:-}" node "$ROOT/tools/browse.mjs" http://localhost:8080/game/index.html "$OUT" "$TIMES"
