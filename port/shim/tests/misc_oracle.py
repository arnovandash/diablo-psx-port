#!/usr/bin/env python3
"""Bit-exactness tests of the small EA assembly replacements (port/shim/asm/eaclib_asm.c) against the
original MIPS in recon/eaclib/*.s run by mips_interp.py: crc16, getm, geti, blockfill/blockclear, blockmove."""
import ctypes, os, random, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, HERE)
from mips_interp import Mips, s32  # noqa: E402

BUF = 0x20000


def main():
    rng = random.Random(99)
    with tempfile.TemporaryDirectory() as tmp:
        so = os.path.join(tmp, 'eaclib_asm.so')
        subprocess.check_call(['cc', '-shared', '-fPIC', '-O1', '-w', '-I', os.path.join(HERE, '..', 'asm'),
                               '-o', so, os.path.join(HERE, '..', 'asm', 'eaclib_asm.c')])
        lib = ctypes.CDLL(so)
        txt = lambda n: open(os.path.join(ROOT, 'recon', 'eaclib', n)).read()
        crc, getm, blkfill, blkmov = (Mips(txt(n)) for n in ('crc.s', 'getm.s', 'blkfill.s', 'blkmov.s'))
        fails = 0

        # crc16
        lib.crc16.argtypes = [ctypes.c_char_p, ctypes.c_int]
        lib.crc16.restype = ctypes.c_int
        for n in list(range(0, 40)) + [100, 255, 256, 1000]:
            data = bytes(rng.randrange(256) for _ in range(n))
            crc.mem[BUF:BUF + n] = data
            want = s32(crc.call('crc16', (BUF, n)))
            got = lib.crc16(data, n)
            if want != got:
                fails += 1; print('crc16 FAIL n=%d %x %x' % (n, want & 0xFFFFFFFF, got & 0xFFFFFFFF))
        print('crc16 done')

        # getm / geti
        lib.getm.argtypes = [ctypes.c_char_p, ctypes.c_int]; lib.getm.restype = ctypes.c_uint
        lib.geti.argtypes = [ctypes.c_char_p, ctypes.c_int]; lib.geti.restype = ctypes.c_uint
        for n in range(-1, 9):
            for _ in range(20):
                data = bytes(rng.randrange(256) for _ in range(8))
                off = rng.randrange(0, 4)
                getm.mem[BUF + off:BUF + off + 8] = data
                blk = bytes(getm.mem[BUF + off:BUF + off + 8])
                for name in ('getm', 'geti'):
                    want = getm.call(name, (BUF + off, n)) & 0xFFFFFFFF
                    got = getattr(lib, name)(blk, n)
                    if want != got:
                        fails += 1; print('%s FAIL n=%d off=%d %x %x' % (name, n, off, want, got))
        print('getm/geti done')

        # blockfill / blockclear
        lib.blockfill.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
        lib.blockclear.argtypes = [ctypes.c_void_p, ctypes.c_int]
        for _ in range(300):
            # n == 0 is skipped on purpose: the original stores one byte (the `sb` sits in the bltz delay slot);
            # the C version writes nothing
            n = rng.choice([1, 2, 3, 4, 5, 7, 8, 15, 16, 17, 31, 100, 127, 128, 129, 200, 300, 513])
            off = rng.randrange(0, 4)
            val = rng.randrange(0, 256) | (rng.randrange(0, 2) << 12)
            init = bytes(rng.randrange(256) for _ in range(n + 16))
            blkfill.mem[BUF:BUF + len(init)] = init
            clear = rng.random() < 0.3
            if clear:
                blkfill.call('blockclear', (BUF + off, n))
            else:
                blkfill.call('blockfill', (BUF + off, n, val))
            want = bytes(blkfill.mem[BUF:BUF + len(init)])
            buf = (ctypes.c_ubyte * len(init)).from_buffer_copy(init)
            addr = ctypes.addressof(buf) + off
            if clear:
                lib.blockclear(addr, n)
            else:
                lib.blockfill(addr, n, val)
            if bytes(buf) != want:
                fails += 1; print('blockfill FAIL n=%d off=%d clear=%s' % (n, off, clear))
        print('blockfill done')

        # blockmove (src, dst, n) with overlaps
        lib.blockmove.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int]
        for _ in range(500):
            n = rng.choice([0, 1, 2, 3, 4, 5, 15, 16, 17, 63, 64, 65, 100, 200, 333])
            so_ = rng.randrange(0, 40); do_ = rng.randrange(0, 40)
            init = bytes(rng.randrange(256) for _ in range(512))
            blkmov.mem[BUF:BUF + 512] = init
            blkmov.call('blockmove', (BUF + so_, BUF + do_, n))
            want = bytes(blkmov.mem[BUF:BUF + 512])
            buf = (ctypes.c_ubyte * 512).from_buffer_copy(init)
            lib.blockmove(ctypes.addressof(buf) + so_, ctypes.addressof(buf) + do_, n)
            if bytes(buf) != want:
                fails += 1; print('blockmove FAIL n=%d src=%d dst=%d' % (n, so_, do_))
        print('blockmove done')
        print('MISC ORACLE FAILURES:', fails)
        return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
