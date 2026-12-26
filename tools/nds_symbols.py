#!/usr/bin/env python3
"""nds_symbols.py boot.log [elf]: print the log's report lines with the addresses turned into function and line.

The ELF must come from the same build as the ROM (boot.log's first line names it). Uses arm-none-eabi-addr2line,
from the PATH or through tools/nds-docker.sh."""
import os
import re
import shutil
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPORT = re.compile(r'\[(crash|bt|fault|watchdog|fatal|FATAL|HALT)\]')


def resolve(elf, addrs):
    """addrs: code addresses; returns {address: 'function file:line'}."""
    if not addrs:
        return {}
    tool = shutil.which('arm-none-eabi-addr2line')
    cmd = [tool] if tool else [os.path.join(REPO, 'tools/nds-docker.sh'), 'arm-none-eabi-addr2line']
    path, tmp = elf, None
    if not tool:                        # the container only sees the repo: copy an ELF kept elsewhere into it
        if os.path.relpath(elf, REPO).startswith('..'):
            tmp = os.path.join(REPO, 'build-nds-dev', 'symbols-%d.elf' % os.getpid())
            os.makedirs(os.path.dirname(tmp), exist_ok=True)
            shutil.copyfile(elf, tmp)
        path = os.path.relpath(tmp or elf, REPO)
    try:
        out = subprocess.run(cmd + ['-f', '-C', '-e', path] + ['%x' % a for a in addrs], capture_output=True,
                             text=True, stdin=subprocess.DEVNULL, check=True).stdout.splitlines()
    finally:
        if tmp:
            os.remove(tmp)
    return {a: '%s  %s' % (out[2 * i], out[2 * i + 1].replace('/work/', '')) for i, a in enumerate(addrs)}


def symbolise(text, elf):
    lines = [l for l in text.splitlines() if REPORT.search(l) or l.startswith(('[info] bad', '[info] GAL'))]
    found = []
    for l in lines:
        if l.startswith('[bt]'):
            found += [(int(x, 16) & ~1) - 2 for x in l.split()[1:]]   # inside the call, not after it
        found += [int(x, 16) & ~1 for x in re.findall(r'\b(?:pc|lr)=([0-9a-f]{8})', l)]
    names = resolve(elf, sorted(set(a for a in found if 0x01000000 <= a < 0x02400000)))
    out = []
    for l in lines:
        out.append(l)
        if l.startswith('[bt]'):
            out += ['    %08x %s' % (a, names.get(a, '?')) for a in ((int(x, 16) & ~1) - 2 for x in l.split()[1:])]
        for k, x in re.findall(r'\b(pc|lr)=([0-9a-f]{8})', l):
            out.append('    %s %s' % (k, names.get(int(x, 16) & ~1, '?')))
    return '\n'.join(out)


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    elf = sys.argv[2] if len(sys.argv) > 2 else os.path.join(REPO, 'build-nds-dev/diablo_nds.elf')
    with open(sys.argv[1], errors='replace') as f:
        print(symbolise(f.read(), os.path.abspath(elf)))
