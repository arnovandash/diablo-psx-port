#!/usr/bin/env python3
"""Generate wasm32 layout checks from the `/* sizeof N */` and `/* +0xOFF */` comments in recon headers.
usage: gen_layout_checks.py OUTDIR   -> writes OUTDIR/chk_<header>.cpp for every header that has size comments.
Each TU includes one header and static-asserts sizeof/offsetof (typedef-array trick: valid in gnu++98).
Compile with tools/check_layouts.sh."""
import re, sys, os, glob
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
out = sys.argv[1]; os.makedirs(out, exist_ok=True)
hdrs = sorted(glob.glob(root + '/recon/psxsrc/*.h') + glob.glob(root + '/recon/source/gen/structs_*.h') + glob.glob(root + '/recon/glibdev/*.h'))
n = 0
for h in hdrs:
    src = open(h, errors='replace').read()
    cur = None; checks = []; seen = set()
    for l in src.split('\n'):
        m = re.match(r'\s*(?:struct|class)\s+(\w+)\s*\{\s*(?:/\*\s*sizeof\s+(\d+))?', l)
        if m:
            cur = m.group(1)
            if m.group(2) and cur not in seen:
                seen.add(cur)
                checks.append((f'sizeof({cur})', m.group(2), f'sizeof {cur}'))
            continue
        if re.match(r'\};', l): cur = None; continue
        if cur:
            mo = re.match(r'\s+[^;(:]*?\b(\w+)(?:\[[^\]]*\])*;\s*/\*\s*\+0x([0-9A-Fa-f]+)', l)
            if mo and '(' not in l.split(';')[0]:
                checks.append((f'__builtin_offsetof({cur}, {mo.group(1)})', '0x' + mo.group(2), f'{cur}.{mo.group(1)}'))
    if not checks: continue
    name = os.path.basename(h)[:-2]
    body = ['#include "diabpsx_types.h"', '#include "psxsrc/psyq.h"', f'#include "{os.path.relpath(h, root + "/recon")}"']
    for i, (e, v, d) in enumerate(checks):
        body.append(f'typedef char chk_{name}_{i}[({e}) == ({v}) ? 1 : -1];   /* {d} */')
    open(f'{out}/chk_{name}.cpp', 'w').write('\n'.join(body) + '\n')
    n += 1
print(n, 'check TUs in', out)
