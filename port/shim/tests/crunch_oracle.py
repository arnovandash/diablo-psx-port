#!/usr/bin/env python3
"""Bit-exactness test: C crunch/decrunch (port/shim/asm/crunch.c) vs the original MIPS in
recon/psxsrc/crunch.s, executed by mips_interp.py.  Run from anywhere: python3 -I crunch_oracle.py
(needs a host C compiler `cc`).  Optional: pass a file path to also test real data."""
import os, random, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, HERE)
from mips_interp import Mips  # noqa: E402

SRC_ADDR, DST_ADDR = 0x10000, 0x100000


def build_cli(tmp):
    exe = os.path.join(tmp, 'crunch_cli')
    subprocess.check_call(['cc', '-O1', '-std=gnu99', '-o', exe,
                           os.path.join(HERE, '..', 'asm', 'crunch.c'), os.path.join(HERE, 'crunch_cli.c')])
    return exe


def oracle_crunch(cpu, data, window):
    cpu.mem[SRC_ADDR:SRC_ADDR + len(data)] = data
    # sentinel bytes after the buffer: the original reads one byte past the end
    cpu.mem[SRC_ADDR + len(data):SRC_ADDR + len(data) + 8] = b'\x00' * 8
    n = cpu.call('crunch', (SRC_ADDR, DST_ADDR, len(data), window))
    return bytes(cpu.mem[DST_ADDR:DST_ADDR + n]), n


def oracle_decrunch(cpu, packed, outlen):
    cpu.mem[SRC_ADDR:SRC_ADDR + len(packed)] = packed
    cpu.mem[DST_ADDR:DST_ADDR + outlen + 16] = b'\xAA' * (outlen + 16)
    rv = cpu.call('decrunch', (DST_ADDR, SRC_ADDR, len(packed)))
    return bytes(cpu.mem[DST_ADDR:DST_ADDR + outlen]), rv - (1 << 32) if rv & 0x80000000 else rv


def cases(rng):
    yield 'one', bytes([7])
    yield 'two', bytes([7, 7])
    yield 'three', b'abc'
    yield 'zeros64', bytes(64)
    yield 'zeros700', bytes(700)
    yield 'rand300', bytes(rng.randrange(256) for _ in range(300))
    yield 'rand700', bytes(rng.randrange(256) for _ in range(700))
    yield 'text', (b'the quick brown fox jumps over the lazy dog. ' * 20)[:900]
    yield 'abab', b'ab' * 300
    yield 'abc', (b'abcabcabd' * 60)
    for i in range(6):
        n = rng.randrange(1, 600)
        alphabet = rng.choice([2, 3, 8, 256])
        yield 'rnd%d_%d_%d' % (i, n, alphabet), bytes(rng.randrange(alphabet) for _ in range(n))
    # structured: repeats at assorted distances
    base = bytes(rng.randrange(256) for _ in range(500))
    buf = bytearray(base)
    for _ in range(30):
        d = rng.randrange(1, 450)
        l = rng.randrange(2, 60)
        s = rng.randrange(0, len(buf) - d - 1)
        buf += buf[s:s + l]
    yield 'struct', bytes(buf)


def main():
    rng = random.Random(1234)
    extra = sys.argv[1:]
    with tempfile.TemporaryDirectory() as tmp:
        exe = build_cli(tmp)
        asm = open(os.path.join(ROOT, 'recon', 'psxsrc', 'crunch.s')).read()
        fails = 0
        tests = list(cases(rng))
        for f in extra:
            tests.append((f, open(f, 'rb').read()))
        for name, data in tests:
            for window in (0x100, 0x400, 0x800):
                if len(data) > 1500 and window == 0x800 and not extra:
                    continue
                cpu = Mips(asm)
                want, _ = oracle_crunch(cpu, data, window)
                inp = os.path.join(tmp, 'in'); outp = os.path.join(tmp, 'out')
                open(inp, 'wb').write(data)
                subprocess.check_call([exe, 'c', str(window), inp, outp])
                got = open(outp, 'rb').read()
                ok = got == want
                # decode cross-checks
                cpu2 = Mips(asm)
                dec_o, rv_o = oracle_decrunch(cpu2, want, len(data))
                open(inp, 'wb').write(want)
                out2 = os.path.join(tmp, 'out2')
                res = subprocess.check_output([exe, 'd', inp, out2, str(len(data))]).decode().strip()
                dec_c = open(out2, 'rb').read()
                ok = ok and dec_o == data and rv_o == 0 and dec_c == data and res == '0'
                print('%-14s win=%-5x len=%-5d packed=%-5d %s' % (name[:14], window, len(data), len(want), 'OK' if ok else 'FAIL'))
                if not ok:
                    fails += 1
                    print('   crunch equal:', got == want, 'oracle dec ok:', dec_o == data, rv_o, 'c dec ok:', dec_c == data, res)
        print('FAILURES:', fails)
        return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
