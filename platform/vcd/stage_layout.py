#!/usr/bin/env python3
"""Stage extracted disc data for the virtual CD and give it its own consistent layout.

usage: stage_layout.py <usa dir> <dst dir> <jp dir or ''> <keep names...>

The virtual disc is the USA disc with the Japanese LUMP.BIN/LUMP.DIR substituted (the code is the Japanese build).
The Japanese LUMP.BIN is longer than the USA one (31990 vs 31983 sectors), so it cannot sit at the USA LBA (the
extra sectors would overlay STREAM1.BIN). Every substituted file that does not fit its USA extent is moved behind
the end of the USA disc; the ISO9660 root directory and the volume size (system sectors 16 and 22, which the game
reads itself through eaclib cdromdirectoryentry) are patched to match, and vcd.idx is written with the same
numbers, so index, directory and file sizes always agree.
"""
import json, os, shutil, struct, sys

usa, dst, jp = sys.argv[1], sys.argv[2], sys.argv[3]
keep = set(sys.argv[4:])
SECT = 2048

def sectors(n):
    return (n + SECT - 1) // SECT

m = json.load(open(os.path.join(usa, 'manifest.json')))
files = {f['name']: dict(name=f['name'], lba=f['lba'], size=f['size_bytes'], sectors=f['sector_count'],
                         src=os.path.join(usa, f['path'])) for f in m['files']}
total = m['total_sectors']

# Japanese overrides (data/jp/manifest.json + files/)
if jp and os.path.exists(os.path.join(jp, 'manifest.json')):
    jm = json.load(open(os.path.join(jp, 'manifest.json')))
    for f in jm['files']:
        if f['name'] not in ('LUMP.BIN', 'LUMP.DIR') or f['name'] not in files:
            continue
        e = files[f['name']]
        e['src'] = os.path.join(jp, f['path'])
        e['size'] = os.path.getsize(e['src'])
        n = sectors(e['size'])
        if n > e['sectors']:                    # does not fit the USA extent: move it behind the disc
            e['lba'] = total
            total += n
        e['sectors'] = n
        print('override %s: %d bytes, %d sectors at LBA %d' % (f['name'], e['size'], n, e['lba']))

# no overlaps, ever
ext = sorted((e['lba'], e['lba'] + e['sectors'], e['name']) for e in files.values())
for (a0, a1, an), (b0, b1, bn) in zip(ext, ext[1:]):
    if b0 < a1:
        sys.exit('layout overlap: %s [%d,%d) and %s [%d,%d)' % (an, a0, a1, bn, b0, b1))

# system sectors -> 24 x 2048 user data, patched
raw = open(os.path.join(usa, 'system_sectors.bin'), 'rb').read()
if len(raw) == 24 * 2352:
    sysd = bytearray(b''.join(raw[i * 2352 + 24:i * 2352 + 24 + SECT] for i in range(24)))
else:
    sysd = bytearray(raw)
pvd = 16 * SECT
assert sysd[pvd + 1:pvd + 6] == b'CD001'
struct.pack_into('<I', sysd, pvd + 80, total); struct.pack_into('>I', sysd, pvd + 84, total)
root = struct.unpack_from('<I', sysd, pvd + 158)[0]
rlen = struct.unpack_from('<I', sysd, pvd + 166)[0]
patched = 0
for s in range(root, root + sectors(rlen)):
    off = s * SECT
    while off < (s + 1) * SECT and sysd[off]:
        L = sysd[off]
        nm = bytes(sysd[off + 33:off + 33 + sysd[off + 32]]).decode('ascii', 'replace').split(';')[0]
        if nm in files:
            e = files[nm]
            for fmt, o, v in (('<I', 2, e['lba']), ('>I', 6, e['lba']), ('<I', 10, e['size']), ('>I', 14, e['size'])):
                if struct.unpack_from(fmt, sysd, off + o)[0] != v:
                    struct.pack_into(fmt, sysd, off + o, v); patched += 1
        off += L
print('patched %d directory fields, disc = %d sectors' % (patched, total))

os.makedirs(dst, exist_ok=True)
lines = ['@total %d 0 0' % total]
for e in sorted(files.values(), key=lambda e: e['lba']):
    lines.append('%s %d %d %d' % (e['name'], e['lba'], e['sectors'], e['size']))
    if e['name'] in keep:
        d = os.path.join(dst, e['name'])
        if os.path.exists(d):
            os.remove(d)
        try: os.link(e['src'], d)
        except OSError: shutil.copyfile(e['src'], d)
open(os.path.join(dst, 'SYSTEM_SECTORS'), 'wb').write(bytes(sysd))
open(os.path.join(dst, 'vcd.idx'), 'w').write('\n'.join(lines) + '\n')
print('staged', len(keep), 'files ->', dst)
