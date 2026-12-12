#!/usr/bin/env python3
"""List function symbols whose wasm signature differs between wasm32 relocatable objects (wasm-ld stops at the
first undefined-vs-undefined clash, so this lists them all). usage: wasm_sigcheck.py obj.o ... """
import sys, collections
def leb(b, i):
    r = 0; s = 0
    while True:
        x = b[i]; i += 1; r |= (x & 0x7f) << s; s += 7
        if not x & 0x80: return r, i
def name(b, i):
    n, i = leb(b, i); return b[i:i+n].decode(), i+n
def parse_imports(path):
    b = open(path, 'rb').read(); i = 8; res = set()
    while i < len(b):
        sid = b[i]; i += 1; sz, i = leb(b, i); end = i + sz
        if sid == 2:
            n, j = leb(b, i)
            for _ in range(n):
                m, j = name(b, j); f, j = name(b, j); k = b[j]; j += 1
                if k == 0: t, j = leb(b, j); res.add(f)
                elif k in (1, 2):
                    if k == 1: j += 1
                    fl = b[j]; j += 1; _, j = leb(b, j)
                    if fl & 1: _, j = leb(b, j)
                elif k == 3: j += 2
                elif k == 4: j += 1; _, j = leb(b, j)
        i = end
    return res
def parse(path):
    b = open(path, 'rb').read(); i = 8
    types = []; imports = []; funcs = []; syms = []; datasyms = []
    while i < len(b):
        sid = b[i]; i += 1; sz, i = leb(b, i); end = i + sz
        if sid == 1:
            n, j = leb(b, i)
            for _ in range(n):
                j += 1; np_, j = leb(b, j); p = tuple(b[j:j+np_]); j += np_; nr, j = leb(b, j); r = tuple(b[j:j+nr]); j += nr; types.append((p, r))
        elif sid == 2:
            n, j = leb(b, i)
            for _ in range(n):
                m, j = name(b, j); f, j = name(b, j); k = b[j]; j += 1
                if k == 0: t, j = leb(b, j); imports.append((f, t))
                elif k == 1: j += 1; fl = b[j]; j += 1; _, j = leb(b, j); (_, j) = leb(b, j) if fl & 1 else (0, j)
                elif k == 2: fl = b[j]; j += 1; _, j = leb(b, j); (_, j) = leb(b, j) if fl & 1 else (0, j)
                elif k == 3: j += 2
                elif k == 4: j += 1; _, j = leb(b, j)
        elif sid == 3:
            n, j = leb(b, i)
            for _ in range(n): t, j = leb(b, j); funcs.append(t)
        elif sid == 0:
            nm, j = name(b, i)
            if nm == 'linking':
                _, j = leb(b, j)
                while j < end:
                    st = b[j]; j += 1; ssz, j = leb(b, j); send = j + ssz
                    if st == 8:
                        n, k = leb(b, j)
                        for _ in range(n):
                            kind = b[k]; k += 1; fl, k = leb(b, k)
                            if kind == 0:
                                idx, k = leb(b, k)
                                if (fl & 0x10) and idx >= len(imports) or not (fl & 0x10):
                                    nm2, k = name(b, k)
                                else: nm2 = imports[idx][0] if idx < len(imports) else '?'
                                syms.append((nm2, idx, bool(fl & 0x10)))
                            elif kind == 1:
                                nm2, k = name(b, k)
                                datasyms.append((nm2, bool(fl & 0x10)))
                                if not (fl & 0x10):
                                    _, k = leb(b, k); _, k = leb(b, k); _, k = leb(b, k)
                            elif kind in (2, 4, 5):
                                idx, k = leb(b, k)
                                if (fl & 0x10) == 0 or (fl & 0x40): nm2, k = name(b, k)
                            elif kind == 3:
                                if fl & 0x10: _, k = leb(b, k)
                                else: nm2, k = name(b, k)
                    j = send
        i = end
    out = {}
    for nm, idx, undef in syms:
        if idx < len(imports): t = types[imports[idx][1]]
        else: t = types[funcs[idx - len(imports)]]
        out[nm] = t
    return out, datasyms
seen = collections.defaultdict(dict)
args = [a for a in sys.argv[1:] if not a.startswith('--')]
undef_mode = '--undef' in sys.argv
defd = set(); undef = collections.defaultdict(set)
for p in args:
    fs, ds = parse(p)
    for nm, t in fs.items(): seen[nm][p] = t
    for nm, u in ds:
        (undef[nm].add(p.split('/')[-1]) if u else defd.add(nm))
    # function symbols: undefined iff imported
    imp = parse_imports(p)
    for nm in fs:
        if nm in imp: undef[nm].add(p.split('/')[-1])
        else: defd.add(nm)
if undef_mode:
    for nm in sorted(undef):
        if nm not in defd: print(nm, ' '.join(sorted(undef[nm]))[:100])
    sys.exit(0)
bad = 0
for nm, d in sorted(seen.items()):
    if len(set(d.values())) > 1:
        bad += 1; print(nm)
        groups = collections.defaultdict(list)
        for p, t in d.items(): groups[t].append(p.split('/')[-1])
        for t, ps in groups.items(): print('   (%s)->%s :' % (','.join(map(str, t[0])), t[1] and 'val' or 'void'), ' '.join(ps)[:150])
print(bad, 'signature clashes')
