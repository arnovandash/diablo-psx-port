# diablo-psx-port

Host port of the Diablo PlayStation decompilation (Climax 1998, Japanese build SLPS-01416, linked 1998-05-29)
from [diabpsx/psx_decomp](https://github.com/diabpsx/psx_decomp). Phase 0 target: wasm32 (Emscripten, browser on macOS),
which keeps the original 32-bit data model and doubles as the reference for the Nintendo DS port.

## Layout
- `third_party/psx_decomp/` - upstream decomp (submodule, read-only), pinned at 6c4094c.
- `third_party/PsyCross/` - PsyQ SDK reimplementation (submodule).
- `recon/` - working copy of upstream `recon/`. The first commit imports it unmodified; our port edits are
  `git diff <import commit> -- recon`. Keep edits minimal and guard them with `#ifdef DIABLO_PORT`.
- `port/include/` - force-included prelude and port headers.
- `port/shim/` - replacements for Sony SDK functions PsyCross lacks, hand-assembly (.s) replacements, hardware stubs.
- `platform/` - host main loop, virtual CD, input mapping.
- `tools/` - data extraction and helper scripts.
- `data/` - game data extracted from the user's own disc (gitignored, never committed).

Game data is copyrighted and not included. Use your own disc.
