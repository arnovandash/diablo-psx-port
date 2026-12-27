# diablo-psx-port

Host port of the Diablo PlayStation decompilation (Climax 1998, Japanese build SLPS-01416, linked 1998-05-29)
from [diabpsx/psx_decomp](https://github.com/diabpsx/psx_decomp). Phase 0 target: wasm32 (Emscripten, browser on macOS),
which keeps the original 32-bit data model and doubles as the reference for the Nintendo DS port.

The Sony PsyQ SDK the game was written against (LIBGPU, LIBSPU, LIBCD, LIBETC and friends) is provided by
[PsyCross](https://github.com/OpenDriver2/PsyCross) from the OpenDriver2 project (MIT), which reimplements it on
SDL2, OpenGL and OpenAL. The submodule is our private fork of it, shared with our other PS1 ports; our fixes are
commits there. The planned Nintendo DS build replaces PsyCross's
render, audio, pad and CD layers with a DS backend.

## Screenshots
Nintendo DS build (`nds-port`) in melonDS, top screen at 2x.

| | |
|---|---|
| ![Title menu](docs/screenshots/ds-title.png) | ![Tristram](docs/screenshots/ds-town.png) |
| Title menu with the selection glows | Tristram at night |
| ![Targeted NPC](docs/screenshots/ds-npc.png) | ![In-game menu](docs/screenshots/ds-menu.png) |
| Griswold targeted: solid body, blended outline | See-through in-game menu |
| ![Cathedral level 1](docs/screenshots/ds-dungeon.png) | |
| Cathedral level 1 with an additive torch glow | |

## Layout
- `third_party/psx_decomp/` - upstream decomp (submodule, read-only), pinned at 6c4094c.
- `third_party/PsyCross/` - [PsyCross](https://github.com/OpenDriver2/PsyCross), the PsyQ SDK reimplementation (submodule, MIT): our private fork, shared with our other PS1 ports.
- `recon/` - working copy of upstream `recon/`. The first commit imports it unmodified; our port edits are
  `git diff <import commit> -- recon`. Keep edits minimal and guard them with `#ifdef DIABLO_PORT`.
- `port/include/` - force-included prelude and port headers.
- `port/shim/` - replacements for Sony SDK functions PsyCross lacks, hand-assembly (.s) replacements, hardware stubs.
- `platform/` - host main loop, virtual CD, input mapping; `platform/nds/` holds the native Nintendo DS backend (ARM9 runtime, PsyQ shims, DS 3D GX GPU).
- `tools/` - data extraction, build helpers, and `nds-docker.sh` (BlocksDS Docker wrapper).
- `data/` - game data extracted from the user's own disc (gitignored, never committed).

Game data is copyrighted and not included. Use your own disc.

## Running it locally (browser, wasm32)
```
emcmake cmake -B build-web -DDIABLO_LINK_GAME=ON
data: python3 tools/extract_disc.py <usa.bin> data/usa ; python3 tools/extract_disc.py --only LUMP.BIN LUMP.DIR <jp.bin> data/jp
platform/vcd/stage_data.sh                              # stages the (Japanese overlay) LUMP + USA files into build-web/game/stage
emmake make -C build-web -j10 diablo_game
tools/serve.sh                                          # http://localhost:8080/game/index.html
```
Keyboard: Enter = Start, V = Circle (select/confirm, interact), Z = Triangle (back), C = Cross, X = Square,
arrow keys = D-pad, Space = Select. Click the page once first so it has keyboard focus. New game: Enter at the title,
V on NEW GAME, V on ONE (browser only; the DS goes straight to the classes), V on WARRIOR, Enter to accept the name, V on difficulty; about 10 s of loading, then Tristram.
Headless driver: `KEYS="7:Enter,11:v,14:v:600,40:ArrowUp:4000" node tools/browse.mjs <url> <outdir> <shot times>`
(key spec `seconds:Key[:holdMs]`).

## Enhancements
All gameplay and display enhancements live under **Options → ENHANCEMENTS** and persist in `config/enhancements.cfg`. Save Options stores a copy that Load Options restores:
- **Run in Town** (`OFF` / `ON`, default `OFF`) - double walking speed in Tristram; dungeons remain vanilla speed.
- **Gamma** (`0.70`–`1.50`, default `1.00`) - adjustable display gamma.
- **Buttons** (`PSX` / `ABXY`, default `PSX`) - switch in-game button prompt icons between PlayStation and Nintendo DS `ABXY` glyphs.
- **Auto Gold Pickup** (`OFF` / `ON`, default `ON`) - automatically pick up gold piles on or adjacent to the player's tile (when inventory has space).

Display preview presets in the browser bar include Nintendo DS native `256×192` (`?res=nds&scale=3`) with a crisp 1:1 pixel font (`?font=psx` to compare against the original PSX font).

## Nintendo DS build (experimental, `nds-port`)
```
tools/nds-docker.sh make -C platform/nds rom -j8          # outputs build-nds/diablo_nds.nds (bare 4 MB DS Lite Main RAM)
```
For testing: `make ... rom DEV=1` builds `build-nds-dev/diablo_nds_dev.nds` with cheats (hold Select: A invincible, B one hit kills, d-pad to the stairs or another level), and `BOUNDS=1` adds array index checks. `boot.log` on the card records level loads and crash reports; symbolise it with `tools/nds_symbols.py boot.log <elf>`. Soak results: `docs/soak-ledger.md`.

Stage extracted disc files from `build-web/game/stage/` into `diablo/` on the SD card (for melonDS, point its DLDI SD folder sync at `build-nds/sdroot/`).

- **Next:** one large test on a real DS Lite, checklist in `docs/ds-test-plan.md`. Two players is not offered on the DS; over DS Download Play it is a stretch goal for much later.
- **Status:** runs on a real DS Lite on bare 4 MB Main RAM (movies, sound, saves, sleep), and in melonDS: front end, Tristram and the dungeon, with additive glows, see-through menus, target outlines and gamma. The game is paced at 30 logic steps a second; a real DS ran dungeon level 1 at 21 to 30 fps before the latest drawing optimisations, which have not been measured on hardware yet.
- **Audio:** music, speech streams and sound effects through a software SPU (PS1 ADPCM decoded and mixed on the ARM9 at 22 kHz, played by Maxmod).
- **Movies (DS):** convert them once with `python3 tools/convert_movies.py data/usa/files data/dsv` (needs ffmpeg, about 225 MB) and copy the `.DSV` files to `/diablo/` on the card. Start skips all startup movies, A, B or a tap skips one. Without the files the game skips them.
- **Touch panel (DS, in progress):** the lower screen has buttons for Inventory, Character, Spell book, Quest log, Automap, Belt, Quick spell, Health and Mana potions, L2, R2 and the debug log. They press whatever buttons the game's control setup uses. In the belt list A uses an item; a scroll with a target is then placed with X.
- **WIP:** movies in the browser build.
