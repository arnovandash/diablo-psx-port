# Stability soak: results and crash ledger (DS build)

Harness: `~/work/diablo/soak/` (outside the repo). `soak.py` drives the developer ROM (`DEV=1`) on the melonDS bench,
one emulator and card per run, dungeon seeds fixed from the run's seed. Run folders: `soak/runs/<name>/`.
Symbolise any log with `tools/nds_symbols.py boot.log <elf of that build>`.

## What boot.log records

Build identity (first line), one line per level load stage, a `[level]` line per loaded level (class, level, set level,
dungeon seed, position, hit points, free memory), and reports for `DBG_Error`, `DBG_Halt`, `abort()`, data aborts and
the watchdog (no interrupt poll, no progress, load too long), each with a backtrace. The log is flushed before halting;
the previous run's log is kept as `boot_prev.log`. Not proven: the data abort handler (the bench emulator does not call
it), and every report path on a real DS.

## Failures

| # | Seed / class / level | Symptom | Root cause | Fix | Status |
|---|---|---|---|---|---|
| 1 | seed 102 warrior L14; seeds 101/102, deep levels | Halt `tasker.c` line 342 (task stack overwritten); earlier random halts and a level 13 load that never ended are probably the same | DS port ran the level generators on the game task's 40 KB stack (`GSYS_SetStackAndJump` only called the function). Generators measured at up to 45,780 bytes. The PS1 gives them their own 80 KB | `gsys.c`: DS switches to the 80 KB stack (`arm9_call_on_stack`). DS only (web tasks have 80 KB stacks) | Fixed |
| 2 | seed 102 sorcerer L4 (level seed 769311306) | Halt `DPIECE.cpp` line 122, piece 31293 at 66,62 | `ObjSetMini` reached `pMegaTiles` as `DebugMonsters + 0x20`, valid only in the PS1 link order. **Shared game code (web too)** | `objects.cpp`: read `pMegaTiles + (v - 1) * 8` | Fixed (the seed's run passed L4 afterwards) |
| 3 | any game reaching level 8 (found by the bounds build) | Level 8 set piece box read from and written into the lighting map | `nSxy[16]` indexed up to 19. **Shared game code** | 20 entries | Fixed |
| 4 | bounds build at boot, all seeds | Data abort inside the new crash reporter | The backtrace treated any stack word in 0x01000000-0x02000000 as ITCM and read it; most of that range faults. A real crash report would have crashed | `nds_report.c`: only the linked ITCM range, stop at the end of RAM and DTCM | Fixed |
| 5 | bounds seed 201, L10 and L12 | Watchdog stopped the game during a level load ("no interrupt poll") | A generator does not poll interrupts; 14 s measured in the normal build, more when instrumented. The hang limit was 10 s | 60 s during a level load, 10 s otherwise | Fixed, confirmed by r9-bounds (seed 201 reaches L16) |
| 6 | seed 601 warrior L3 (cast every spell) | Watchdog: hang in `MAI_Golum` / `DirOK` | The search for a free direction loops while `j != md`; with `md` 0 and the golem boxed in, `j` goes 8, 1, 2, ... for ever. **In the retail game code (web too)**: anyone casting Golem can hit it | `monster.cpp`: compare `j & 7` with `md` | Fixed, the same seed passes (golem-fix) |
| 7 | seed 702 sorcerer, loading L11 (timing dependent) | Watchdog stopped the game at the start of a load ("level load too long") | The load start time was stored as `ms \| 1`; a timer tick in the same millisecond saw it one ms in the future and the unsigned difference wrapped. **In the normal ROM too** (part of the new logging) | `nds_report.c`: store the time itself (0 means no load) | Fixed; final3 runs |

## Results on the final build (2026-12-24 to 26)

Final results 2026-12-26. Developer ROM `soak/final3/diablo_nds_dev.nds` (sha256 `0baeac53898e`), normal ROM `build-nds/diablo_nds.nds`
(sha256 `2a8f7621a0c7`), both built with all the fixes above; `build-web` also builds (not played).

| What | Seeds | Result |
|---|---|---|
| Full descent to L16, warrior | 801, 802, 803 | 3 of 3 |
| Full descent to L16, rogue | 801, 802, 803 | 3 of 3 |
| Full descent to L16, sorcerer | 801, 802, 803 | 3 of 3 (801 on its rerun; the first try stopped on a harness error) |
| Towners and shop menus, inventory and panel screens, every PSX spell (124 casts), town portal, three quest areas, save/load/power cycle/death/quit/new game | 601, all classes | all pass |
| Random input on L1, 4, 8, 12, 15 | 601, all classes | 3 of 3 |
| Kill Diablo, ending, back to the menu | 601 | 3 of 3 |
| Normal ROM: walk and fight in town, panels, save, load | 400, all classes | 3 of 3 |

Harness faults seen on the final build (not the game):

- Monkey, first run: all three classes halted with `bad spell cast`: the harness selected spell 16, which the PSX game
  does not have. Removed from its list.
- Monkey, second run: warrior and rogue reported "level 5 did not load". The random input had paused the game and the
  harness asked for the next level while paused (screenshots show PAUSED, `boot.log` has no report). The harness now
  unpauses; Start did unpause every time it was tried. The pause screen can be black when paused at that point.
- Sorcerer seed 801: "level 5 did not load (now 6)": a stair walk in the harness changed level twice.
- Sorcerer ending: the harness warped again before the slow staff swing landed. It now waits.
- The `secs=` values of several thousand in the run files include the Mac sleeping; they are not game timing.

## Out of bounds sites reviewed (bounds build, `DEV=1 BOUNDS=1`) and left alone

- `gman.cpp` (1543, 1837, 1964): trailing arrays declared with a small size. Intended.
- `drlg_l2.cpp` pass 3: loops to `<= DMAXX/DMAXY` as the PC original does; only rewrites the same values.
- `TransList[-1]` (`lighting.cpp`, `player.cpp`): signed `char` index, lands in the last bytes of `dung_map` (border).
- `drlg_l3.cpp` pool and fence tests: reads before the range check, and `spawntable[]` indexed past its end as in the
  PC original (changes generation, cannot crash).
- `coreauto.cpp`, `dpiece.cpp` `GetSOLID(-1, y)`, `items.cpp` `witchitem[20]`: one-element reads.
- `player.cpp` `PosOkPlayer` `monster[7709]`: `InitObjects` places the absent second player at coordinates taken from
  unrelated fields of player 1. Reads only, writes only that unused player.
- `missiles.cpp` `misfiledata[255]`, `plr[id]`/`xyoffs[]` with a monster's id, `coremon.cpp` `object[125]`,
  `spltargt.cpp` `monster[-1]`: reads only.

## Game behaviour, not port faults

- A new level 1 character dies if it fights level 4+ monsters with the cheats off.
- Spells 16, 17, 22 and 25 halt with `bad spell cast` (`do_spell_anim`). The PSX game has no book, scroll or
  animation for them, so only a memory poke can select them. Not reachable in play.

## Second round, 2026-12-27 (emulator)

Covered what the first round left out: shop trades with the values checked, identify, repair, recharge, healer,
Wirt, equip and unequip, a book, a town portal from the belt, the Lazarus quest from the staff to the report,
real fights and levelling without one hit kills, stairs on foot to level 5 and back, lid sleep with save and load
after it, and one 35 minute session (188 level loads, no leak in the free memory figures).

Found and fixed: a data abort on **every unique item** (`MakeItemStr` returned a local; `-w` hid the warning), the
belt list not using a scroll, a missing arrow picture in help texts and swapped X/B badges.

A full build with `-Wreturn-local-addr -Waggressive-loop-optimizations` showed no other returned local. It did show
two loops that read one element past an array (`drlg_l2.cpp` pass 3, above, and the store line drawing in
`stores.cpp`, `stext[i + 1]`); both behave with this compiler and are left.

Harness note: after a quit to the menu the attract movie starts, so a random input run that quits and then waits
for a level reports "did not load". That is not a game fault.

## Not covered

- A real DS: everything here ran on the melonDS bench.
- A whole game played by hand, start to end.
- Every quest reward and every unique item by name.
- The dungeon tile glitch once reported: never seen on the bench.
