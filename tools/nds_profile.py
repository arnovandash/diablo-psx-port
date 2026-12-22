#!/usr/bin/env python3
"""Sampling profile of the DS build on the IPC melonDS bench.

Needs a ROM built with PROF_SAMPLES (touch platform/nds/source/nds_main.c first):
    tools/nds-docker.sh make -C platform/nds rom -j8 PROF_SAMPLES=4096
Run the game to the scene to measure, then:
    tools/nds_profile.py --socket /tmp/diablo-save.sock --frames 1800 [--top 40]

The 1 ms timer interrupt stores the interrupted instruction; this script steps the emulator in short slices,
reads the new samples and maps them to functions with nm. Plain melonDS has no cache timing, so code in main RAM
looks cheaper than on a DS; run the emulator with MELONDS_CACHE_MODEL=1 (bench-scripts/start.sh does) for DS-like
shares. "busy" leaves out the functions in IDLE (spin loops, halt).
"""
import argparse, bisect, collections, os, re, struct, subprocess, sys

# Functions that only wait (the game's spin loops and the CPU halted until an interrupt).
IDLE = {'PSX_SpinPoll', 'PSX_IrqPoll', 'nds_alive', '_Z27VID_NextSyncRoutHasExecutedv', 'nds_platform_ms',
        'nds_platform_vblanks', 'swiWaitForVBlank', 'swiIntrWait', 'systemtask', 'systemtask__c',
        'cothread_yield_irq', 'TSK_Sleep', '_Z10PRIM_Flushv'}   # PRIM_Flush spins until the flip
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IPC = os.path.expanduser('~/work/nintendo_ds/melonds-ipc/ipc_ctl.py')


class Profiler:
    """Collects samples between calls to poll(); the caller advances the emulator (at most ~4 s between polls)."""

    def __init__(self, socket='/tmp/diablo-save.sock', elf=os.path.join(REPO, 'build-nds/diablo_nds.elf')):
        self.socket = socket
        self.funcs, syms = [], {}
        for line in subprocess.run(['nm', '-n', '-S', elf], capture_output=True, text=True).stdout.splitlines():
            q = line.split()
            if len(q) == 3 and q[1] in 'AB':
                syms[q[2]] = int(q[0], 16)
            if len(q) == 4 and q[2] in 'tTwW':
                self.funcs.append((int(q[0], 16), int(q[1], 16), q[3]))
            elif len(q) == 4:
                syms[q[3]] = int(q[0], 16)
        self.funcs.sort()
        self.starts = [f[0] for f in self.funcs]
        self.ring, self.nsym, self.size = syms['nds_prof_pc'], syms['nds_prof_n'], 4096
        self.count = collections.Counter()
        self.last = struct.unpack('<I', self.rd(self.nsym, 4))[0]

    def ipc(self, *args):
        return subprocess.run(['python3', IPC, '--socket', self.socket] + [str(x) for x in args],
                              capture_output=True, text=True).stdout

    def rd(self, addr, n):
        out = b''
        while n:
            k = min(n, 4096)
            t = self.ipc('read-mem', hex(addr), k, '--raw')
            b = bytes.fromhex(re.sub(r'[^0-9a-fA-F]', '', t))
            assert len(b) == k, (len(b), k, t[:80])
            out += b; addr += k; n -= k
        return out

    def name(self, pc):
        pc &= ~1
        i = bisect.bisect_right(self.starts, pc) - 1
        if i >= 0 and pc < self.funcs[i][0] + max(self.funcs[i][1], 1):
            return self.funcs[i][2]
        return '?%08x' % pc

    def poll(self):
        n = struct.unpack('<I', self.rd(self.nsym, 4))[0]
        if n - self.last > self.size:
            print('warning: ring overran, poll more often', file=sys.stderr)
        new = min(n - self.last, self.size)
        buf = self.rd(self.ring, self.size * 4)
        for k in range(n - new, n):
            self.count[self.name(struct.unpack_from('<I', buf, (k % self.size) * 4)[0])] += 1
        self.last = n

    def report(self, top=40, header=''):
        total = sum(self.count.values()) or 1
        idle = sum(c for fn, c in self.count.items() if fn in IDLE or fn.startswith('?01ff6fc'))
        print('%s%d samples, busy %.1f%% (idle: waiting in spin loops or halted)'
              % (header, total, 100.0 * (total - idle) / total))
        acc = 0
        for fn, c in self.count.most_common(top):
            acc += c
            print('%5.1f%% %5.1f%%  %s' % (100.0 * c / total, 100.0 * acc / total, fn))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--socket', default='/tmp/diablo-save.sock')
    ap.add_argument('--frames', type=int, default=1800)
    ap.add_argument('--slice', type=int, default=30, help='frames per step (ring holds 4096 ms)')
    ap.add_argument('--top', type=int, default=40)
    ap.add_argument('--elf', default=os.path.join(REPO, 'build-nds/diablo_nds.elf'))
    a = ap.parse_args()
    p = Profiler(a.socket, a.elf)
    done = 0
    while done < a.frames:
        p.ipc('step', a.slice)
        done += a.slice
        p.poll()
    p.report(a.top, '%d frames: ' % done)


if __name__ == '__main__':
    main()
