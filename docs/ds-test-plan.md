# Test on a real DS Lite

One long session, about two hours, on a bare DS Lite (no expansion pak). Everything so far after the fixes of
2026-12-27 was checked on the melonDS bench only.

## Before you start

1. Build: `tools/nds-docker.sh make -C platform/nds rom -j8` (the normal ROM, no cheats). Copy
   `build-nds/diablo_nds.nds` to the card. The game data in `/diablo/` stays as it is, so do your saves in
   `/diablo/saves`.
2. Keep a copy of `/diablo/saves` from the card on the Mac.
3. Optional second ROM for reaching deep levels quickly: `make ... rom DEV=1`
   (`build-nds-dev/diablo_nds_dev.nds`, hold Select: A invincible, B one hit kills, d-pad to stairs or another
   level). Use it only for section F and on a character you do not care about.
4. Have something to write down the time and level when anything looks or sounds wrong. A phone photo of both
   screens is the best report.

## The log

The game writes `/diablo/boot.log`. At the next start it is renamed to `boot_prev.log`, so **after a crash or
freeze, note what you see, take the card out, and copy both files before starting the game twice.**

Every few seconds the log has a `[hw]` line. The fields that matter:

| Field | Meaning | Expected |
|---|---|---|
| `lvl` | dungeon level (0 = town) | |
| `fps` | frames drawn per second | 20 to 60 |
| `speed` | game speed in percent of the intended 30 steps a second (low while standing still or in a menu) | near 100 while playing |
| `sndgap` | longest time between two sound mixes | under 50 ms |
| `under` | sound buffer ran dry | 0 |
| `sdworst` | slowest card read | a few ms; note large values |
| `late` | late picture uploads / uploads | first number near 0 |

`[load]` lines give the time of every stage of a level load.

## Checklist

### A. Start and menus
- [ ] Startup movies play and Start or a tap skips them.
- [ ] New Game goes straight to the class menu (no one/two player question), back returns to the main menu.
- [ ] Watch the credits from Options, then look at the large headings in the main menu and History: letters, not
      item pictures.
- [ ] Load an old save from before these changes.

### B. Town
- [ ] Talk to every townsperson. Speech is clear, without stutter or repeats.
- [ ] Buy, sell and repair at Griswold; buy and recharge at Adria; identify at Cain; heal at Pepin; look at
      Wirt's item. Gold amounts add up.
- [ ] The button pictures at the bottom of each screen name the button that really works (A select, B back).

### C. Inventory and items
- [ ] Empty squares all have the same shade; occupied squares are red or grey as usual.
- [ ] Equip and unequip weapon, shield, helmet; the numbers on the left change.
- [ ] Read a book (cursor on it, then X). Drink potions from the belt and with the Health and Mana buttons.
- [ ] Belt button, choose a Scroll of Town Portal, press A, move the target, press X. Walk in, then walk back.

### D. Dungeon, levels 1 to 4 and as far as you get
- [ ] Fight normally, level up, spend the stat points.
- [ ] Walk up and down the stairs. Note any load that feels stuck (more than about 15 s).
- [ ] Look for the floor or wall tile glitch you saw before. **If you see it: photo, level number, and where.**
- [ ] Listen during level loads: does the sound stutter or just stop?
- [ ] Open a quest area (Skeleton King tomb, poisoned water) if the game gives you one.
- [ ] Unique items (for example the Butcher's Cleaver): look at one on the floor, pick it up, select it in the
      inventory and at Griswold. An earlier build crashed here.

### E. Endurance and hardware
- [ ] Close the lid for a minute in town, in the dungeon and during a speech; the game and the sound come back,
      and saving still works afterwards.
- [ ] Close the lid for more than 30 minutes once.
- [ ] Play at least an hour without restarting.
- [ ] Save, switch off, start, load. Die once and load from the death screen.
- [ ] Feel: is the speed good enough in a large fight? Note where it is not.

### F. Deep levels (developer ROM)
- [ ] Go down to levels 5, 9, 13 and 16 and fight a little on each: speed, graphics, sound.
- [ ] Level 15: Staff of Lazarus, Cain, the red portal. Inside: read both books, step on the circle in each
      room they open, then on the middle circle to reach Lazarus.

## Bring back

- `/diablo/boot.log` and `/diablo/boot_prev.log` (and both again for each crash),
- photos of anything wrong, with level and what you were doing,
- the save from `/diablo/saves` if something is wrong with a character or a level,
- your answer to: which of these bothers you most (speed, loading, sound, controls, readability)?
