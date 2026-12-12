# tools/

## extract_disc.py

Extracts the game files from a PlayStation 1 disc image (raw MODE2/2352 `.bin`, single track) into a data directory the port can read. It needs only Python 3 stdlib.

The disc image is opened read-only. The extracted data lives under `data/` (gitignored, never commit it).

### Usage

```sh
python3 -I tools/extract_disc.py <bin> <outdir> [--only NAME ...] [--skip-lang TAG[,TAG...]]
```

Full extraction for the USA disc:

```sh
python3 -I tools/extract_disc.py \
  "/path/to/Diablo (USA) (En,Fr,De,Sv).bin" \
  data/usa
```

Options:

- `--only NAME ...` extracts only the named files. Names are ISO9660 names without the `;1` version suffix, matched case-insensitively. An unknown name is an error.
- `--skip-lang TAG[,TAG...]` skips files whose base name ends in `_TAG` before the extension (for example `FOO_FR.BIN` with `--skip-lang fr`). The default skips nothing. The USA disc has no language-tagged names, so this option is a no-op for it.

### What it does

1. Checks the sync pattern of every sector it reads and aborts on a mismatch.
2. Reads the primary volume descriptor at sector 16 and walks the directory tree from the root.
3. For each file, checks the XA submode byte (subheader byte 18) of every sector. The Form 2 bit is `0x20`.
   - No Form 2 sector: writes the 2048-byte user data of each sector, truncated to the file size, to `<outdir>/files/<NAME>`. Stored as `user2048`.
   - Any Form 2 sector: writes the raw 2352-byte sectors to `<outdir>/raw/<NAME>`. Stored as `raw2352`.
   - The sector count is `ceil(size / 2048)`. For `.MOV` files the ISO size counts 2048 bytes per sector, so this equals `size / 2048`.
4. Writes `<outdir>/system_sectors.bin`, the raw 2352-byte copies of sectors 0 to 23 (license area, PVD, root directory). A virtual CD can serve these if the game reads the directory itself.
5. Writes `<outdir>/manifest.json`.
6. Re-reads three random sectors each of `LUMP.BIN` and `STREAM1.BIN` from the output and compares them with the image. It exits non-zero on a mismatch.
7. Prints a summary table (name, LBA, size, sectors, stored_as, Form 2 sector count).

### Output layout

```
<outdir>/
  files/<NAME>        2048-byte user data
  raw/<NAME>          raw 2352-byte sectors (Form 2 files only)
  manifest.json
  system_sectors.bin
```

`manifest.json`:

```json
{
  "source": "Diablo (USA) (En,Fr,De,Sv).bin",
  "sector_size": 2352,
  "total_sectors": 277738,
  "files": [
    {
      "name": "LUMP.BIN",
      "lba": 593,
      "size_bytes": 65501184,
      "sector_count": 31983,
      "stored_as": "user2048",
      "path": "files/LUMP.BIN",
      "form2_sectors": 0
    }
  ]
}
```

- `lba` is the first sector of the file on disc. Sector `n` is at byte `n * 2352` in the image.
- `path` is relative to `<outdir>`.
- `stored_as` tells a virtual CD which layout to serve: `user2048` sectors are 2048 bytes each, `raw2352` sectors are 2352 bytes each.

Re-running with `--only` updates the matching entries and keeps the other entries already in `manifest.json`. A full run replaces the whole file list. `system_sectors.bin` is rewritten on every run.

### Form 2 findings (USA disc)

- Form 2 sectors (submode bit `0x20`) appear in only two runs: LBA 12 to 15 (system area, before the PVD) and LBA 277588 to 277737 (after the last file, `ZZZZZZZZ.ZZZ`, which ends at LBA 277587).
- No file contains a Form 2 sector. All 30 files are stored as `user2048`. The `raw/` directory is empty.
- The `.MOV` files carry XA submode `0x08` (data, Form 1) in the sectors checked, not the video or audio submodes of a typical STR stream. Their 2048-byte user data is what was written.
- The `raw2352` path is not exercised by this disc. It was checked separately against the trailing Form 2 run (150 sectors, written as 352800 bytes).
