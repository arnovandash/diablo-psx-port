#!/usr/bin/env python3
"""Extract files from a PlayStation 1 MODE2/2352 disc image (ISO9660).

Walks the ISO9660 tree of a raw .bin image, writes every file out, and
records where each file lives on disc so a virtual CD can serve sector reads.

    python3 -I tools/extract_disc.py <bin> <outdir> [--only NAME ...] [--skip-lang TAG[,TAG...]]

Outputs under <outdir>:
    files/<NAME>        2048-byte user data (normal files)
    raw/<NAME>          raw 2352-byte sectors (files with any Form 2 sector, e.g. .MOV)
    manifest.json       one entry per extracted file, plus the disc sector count
    system_sectors.bin  raw 2352-byte copies of sectors 0-23 (license, PVD, directory)

Python 3 stdlib only. The source image is opened read-only.
"""

import argparse
import json
import os
import random
import sys

RAW_SECTOR = 2352
USER_OFFSET = 24            # 12 sync + 4 header + 8 XA subheader
FORM1_USER = 2048
SUBMODE_OFFSET = 18         # subheader bytes 16..23; submode is byte 18
FORM2_BIT = 0x20
SYNC = b"\x00" + b"\xff" * 10 + b"\x00"
PVD_SECTOR = 16
SYSTEM_SECTORS = 24
FLAG_DIR = 0x02
FLAG_MULTI_EXTENT = 0x80
VERIFY_NAMES = ("LUMP.BIN", "STREAM1.BIN")
VERIFY_SAMPLES = 3


class Disc:
    def __init__(self, path):
        self.f = open(path, "rb")
        size = os.fstat(self.f.fileno()).st_size
        if size == 0 or size % RAW_SECTOR:
            raise SystemExit(f"{path}: size {size} is not a multiple of {RAW_SECTOR}")
        self.total_sectors = size // RAW_SECTOR

    def read_raw(self, lba, count):
        if lba < 0 or count < 0 or lba + count > self.total_sectors:
            raise SystemExit(f"read past end of disc: lba={lba} count={count}")
        self.f.seek(lba * RAW_SECTOR)
        data = self.f.read(count * RAW_SECTOR)
        if len(data) != count * RAW_SECTOR:
            raise SystemExit(f"short read at lba={lba}")
        return data

    def close(self):
        self.f.close()


def check_sync(buf, first_lba):
    for i in range(len(buf) // RAW_SECTOR):
        if buf[i * RAW_SECTOR:i * RAW_SECTOR + 12] != SYNC:
            raise SystemExit(f"bad sync pattern at lba {first_lba + i}")


def user_bytes(buf, index):
    """First 2048 bytes of user data in sector `index` of raw buffer `buf`."""
    off = index * RAW_SECTOR + USER_OFFSET
    return buf[off:off + FORM1_USER]


def is_form2(buf, index):
    return bool(buf[index * RAW_SECTOR + SUBMODE_OFFSET] & FORM2_BIT)


def sectors_for(size):
    return (size + FORM1_USER - 1) // FORM1_USER


def iso_extent(disc, lba, size):
    """Read an ISO extent (directory or metadata) as 2048-byte user data."""
    count = sectors_for(size)
    buf = disc.read_raw(lba, count)
    check_sync(buf, lba)
    data = b"".join(user_bytes(buf, i) for i in range(count))
    return data[:size]


def walk_tree(disc):
    """Return a list of (path, lba, size) for every non-directory file on the disc."""
    pvd = iso_extent(disc, PVD_SECTOR, FORM1_USER)
    if pvd[0] != 1 or pvd[1:6] != b"CD001":
        raise SystemExit("no ISO9660 primary volume descriptor at sector 16")
    root = pvd[156:190]
    entries = []
    visited = set()

    def walk(lba, size, prefix):
        if lba in visited:
            return
        visited.add(lba)
        data = iso_extent(disc, lba, size)
        i = 0
        while i < len(data):
            rec_len = data[i]
            if rec_len == 0:
                # Records never span sectors; zero padding skips to the next one.
                i = (i // FORM1_USER + 1) * FORM1_USER
                continue
            rec = data[i:i + rec_len]
            i += rec_len
            if len(rec) < 33:
                raise SystemExit(f"truncated directory record in extent at lba {lba}")
            name_len = rec[32]
            name_bytes = rec[33:33 + name_len]
            if name_bytes in (b"\x00", b"\x01"):   # "." and ".."
                continue
            ext_lba = int.from_bytes(rec[2:6], "little")
            ext_size = int.from_bytes(rec[10:14], "little")
            flags = rec[25]
            name = name_bytes.decode("ascii", "replace").split(";")[0]
            path = prefix + name
            if flags & FLAG_DIR:
                walk(ext_lba, ext_size, path + "/")
            else:
                if flags & FLAG_MULTI_EXTENT:
                    raise SystemExit(f"multi-extent file not supported: {path}")
                if any(part in ("", ".", "..") for part in path.split("/")):
                    raise SystemExit(f"unsafe name in ISO: {path!r}")
                entries.append((path, ext_lba, ext_size))

    walk(int.from_bytes(root[2:6], "little"), int.from_bytes(root[10:14], "little"), "")
    return entries


def lang_tag(path):
    """Language tag from a trailing _TAG before the extension, e.g. FOO_FR.BIN -> FR."""
    base = path.rsplit("/", 1)[-1]
    stem = base.rsplit(".", 1)[0]
    if "_" not in stem:
        return None
    return stem.rsplit("_", 1)[1].upper()


def select(entries, only, skip_langs):
    wanted = {n.upper() for n in only} if only else None
    matched = set()
    chosen = []
    for path, lba, size in entries:
        if wanted is not None:
            keys = {path.upper(), path.rsplit("/", 1)[-1].upper()} & wanted
            if not keys:
                continue
            matched |= keys
        if skip_langs and lang_tag(path) in skip_langs:
            continue
        chosen.append((path, lba, size))
    if wanted is not None and wanted - matched:
        raise SystemExit("not on disc: " + ", ".join(sorted(wanted - matched)))
    return chosen


def extract_one(disc, outdir, path, lba, size):
    count = sectors_for(size)
    buf = disc.read_raw(lba, count)
    check_sync(buf, lba)
    form2 = [i for i in range(count) if is_form2(buf, i)]
    if form2:
        stored, sub, other = "raw2352", "raw", "files"
        payload = buf
    else:
        stored, sub, other = "user2048", "files", "raw"
        payload = b"".join(user_bytes(buf, i) for i in range(count))[:size]
    dest = os.path.join(outdir, sub, path)
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    with open(dest, "wb") as f:
        f.write(payload)
    stale = os.path.join(outdir, other, path)
    if os.path.exists(stale):
        os.remove(stale)   # left over from an earlier run with a different storage choice
    return {
        "name": path,
        "lba": lba,
        "size_bytes": size,
        "sector_count": count,
        "stored_as": stored,
        "path": f"{sub}/{path}",
        "form2_sectors": len(form2),
    }


def write_system_sectors(disc, outdir):
    buf = disc.read_raw(0, SYSTEM_SECTORS)
    check_sync(buf, 0)
    with open(os.path.join(outdir, "system_sectors.bin"), "wb") as f:
        f.write(buf)


def write_manifest(outdir, source_name, total_sectors, new_entries):
    path = os.path.join(outdir, "manifest.json")
    merged = {}
    if os.path.exists(path):
        with open(path, "r", encoding="utf-8") as f:
            merged = {e["name"]: e for e in json.load(f).get("files", [])}
    for e in new_entries:
        merged[e["name"]] = e
    doc = {
        "source": source_name,
        "sector_size": RAW_SECTOR,
        "total_sectors": total_sectors,
        "files": [merged[k] for k in sorted(merged)],
    }
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(doc, f, indent=2)
        f.write("\n")
    os.replace(tmp, path)


def verify(disc, outdir, entries):
    """Re-read random sectors of LUMP.BIN and STREAM1.BIN from output and compare to the bin."""
    targets = [e for e in entries if e["name"] in VERIFY_NAMES]
    if not targets:
        print("verify: LUMP.BIN / STREAM1.BIN not extracted in this run, skipping")
        return
    for e in targets:
        count = e["sector_count"]
        if count == 0:
            continue
        picks = sorted(random.sample(range(count), min(VERIFY_SAMPLES, count)))
        with open(os.path.join(outdir, e["path"]), "rb") as f:
            for k in picks:
                lba = e["lba"] + k
                if e["stored_as"] == "user2048":
                    n = min(FORM1_USER, e["size_bytes"] - k * FORM1_USER)
                    f.seek(k * FORM1_USER)
                    got = f.read(n)
                    want = disc.read_raw(lba, 1)[USER_OFFSET:USER_OFFSET + n]
                else:
                    f.seek(k * RAW_SECTOR)
                    got = f.read(RAW_SECTOR)
                    want = disc.read_raw(lba, 1)
                if got != want:
                    raise SystemExit(f"verify FAILED: {e['name']} sector {k} (lba {lba})")
                print(f"verify ok: {e['name']} sector {k} (lba {lba})")


def print_table(rows):
    print()
    print(f"{'name':<20} {'lba':>8} {'size_bytes':>12} {'sectors':>8} {'stored_as':<10} {'form2':>7}")
    print("-" * 70)
    for e in rows:
        print(f"{e['name']:<20} {e['lba']:>8} {e['size_bytes']:>12} {e['sector_count']:>8} "
              f"{e['stored_as']:<10} {e['form2_sectors']:>7}")
    total = sum(e["size_bytes"] for e in rows)
    print("-" * 70)
    print(f"{len(rows)} files, {total} bytes of file data")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("bin", help="raw MODE2/2352 .bin image (read-only)")
    ap.add_argument("outdir", help="output directory")
    ap.add_argument("--only", nargs="+", metavar="NAME",
                    help="extract only these files (ISO names, case-insensitive)")
    ap.add_argument("--skip-lang", default="", metavar="TAG[,TAG...]",
                    help="skip files whose name ends in _TAG before the extension "
                         "(e.g. FOO_FR.BIN with 'fr'); default skips nothing")
    args = ap.parse_args(argv)

    skip_langs = {t.strip().upper() for t in args.skip_lang.split(",") if t.strip()}

    disc = Disc(args.bin)
    try:
        print(f"disc: {disc.total_sectors} sectors ({disc.total_sectors * RAW_SECTOR} bytes)")
        entries = select(walk_tree(disc), args.only, skip_langs)
        os.makedirs(os.path.join(args.outdir, "files"), exist_ok=True)
        os.makedirs(os.path.join(args.outdir, "raw"), exist_ok=True)

        written = []
        for path, lba, size in entries:
            e = extract_one(disc, args.outdir, path, lba, size)
            written.append(e)
            print(f"wrote {e['stored_as']:<9} {e['path']} ({size} bytes)")

        write_system_sectors(disc, args.outdir)
        write_manifest(args.outdir, os.path.basename(args.bin), disc.total_sectors, written)
        verify(disc, args.outdir, written)
        print_table(written)
    finally:
        disc.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
