"""Tiny R3000 interpreter that runs hand-assembly straight from the recon .s text.

Only the integer subset used by crunch.s / crc.s / getm.s / blkfill.s / blkmov.s is implemented
(no GTE, no coprocessors). Used as a bit-exactness oracle for the C replacements.
"""
import re

M32 = 0xFFFFFFFF


def s32(v):
    v &= M32
    return v - (1 << 32) if v & 0x80000000 else v


class Mips:
    HALT = -1

    def __init__(self, text, mem_size=1 << 22, data_base=0x1000):
        self.mem = bytearray(mem_size)
        self.r = [0] * 32
        self.labels = {}
        self.ins = []  # (mnemonic, operands)
        self.data_base = data_base
        self._parse(text)

    # ---- assembler -----------------------------------------------------------------------------
    def _parse(self, text):
        daddr = self.data_base
        section = '.text'
        pending_labels = []
        for raw in text.splitlines():
            line = raw.split('#')[0].strip()
            if not line:
                continue
            while True:
                m = re.match(r'^([.\w$]+):\s*(.*)$', line)
                if not m:
                    break
                pending_labels.append(m.group(1))
                line = m.group(2).strip()
            if not line:
                continue
            parts = line.split(None, 1)
            op = parts[0]
            args = parts[1] if len(parts) > 1 else ''
            if op in ('.text', '.data', '.rdata', '.sdata'):
                section = op
                continue
            if op in ('.set', '.globl', '.align', '.section'):
                if op == '.align':
                    pass
                continue
            if op in ('.word', '.half', '.byte'):
                size = {'.word': 4, '.half': 2, '.byte': 1}[op]
                daddr = (daddr + size - 1) // size * size
                for l in pending_labels:
                    self.labels[l] = daddr
                pending_labels = []
                for v in args.split(','):
                    v = int(v.strip(), 0)
                    self.mem[daddr:daddr + size] = (v & ((1 << (8 * size)) - 1)).to_bytes(size, 'little')
                    daddr += size
                continue
            # instruction
            for l in pending_labels:
                self.labels[l] = ('code', len(self.ins))
            pending_labels = []
            ops = [a.strip() for a in args.split(',')] if args else []
            self.ins.append((op, ops))
        self.data_end = daddr

    def code_index(self, label):
        v = self.labels[label]
        assert isinstance(v, tuple), label
        return v[1]

    # ---- helpers -------------------------------------------------------------------------------
    @staticmethod
    def reg(name):
        name = name.strip()
        assert name.startswith('$'), name
        return int(name[1:])

    def val(self, tok):
        tok = tok.strip()
        if tok.startswith('$'):
            return self.r[self.reg(tok)]
        if tok in self.labels:
            v = self.labels[tok]
            return v if not isinstance(v, tuple) else v[1]
        m = re.match(r'^([.\w]+)\+(\d+)$', tok)
        if m:
            return self.labels[m.group(1)] + int(m.group(2))
        return int(tok, 0)

    def mem_ref(self, tok):
        m = re.match(r'^(-?\w+)\((\$\d+)\)$', tok.strip())
        return (int(m.group(1), 0) + self.r[self.reg(m.group(2))]) & M32

    def rd(self, a, n, signed):
        return int.from_bytes(self.mem[a:a + n], 'little', signed=signed)

    def wr(self, a, n, v):
        self.mem[a:a + n] = (v & ((1 << (8 * n)) - 1)).to_bytes(n, 'little')

    def setr(self, i, v):
        if i:
            self.r[i] = v & M32

    # ---- execution -----------------------------------------------------------------------------
    def call(self, label, args=(), max_steps=200_000_000, sp=0x3F0000):
        for i, a in enumerate(args):
            self.r[4 + i] = a & M32
        self.r[29] = sp
        self.r[31] = self.HALT
        pc = self.code_index(label)
        steps = 0
        while pc != self.HALT:
            steps += 1
            if steps > max_steps:
                raise RuntimeError('step limit')
            pc = self.step(pc)
        return self.r[2]

    def step(self, pc):
        op, o = self.ins[pc]
        r = self.r
        nxt = pc + 1
        # branches / jumps (with delay slot)
        if op in ('beq', 'bne', 'beqz', 'bnez', 'bgez', 'bltz', 'bgtz', 'blez', 'j', 'jal', 'jr', 'bgezal'):
            taken = False
            target = None
            link = None
            if op == 'beq':
                taken = r[self.reg(o[0])] == r[self.reg(o[1])]; target = o[2]
            elif op == 'bne':
                taken = r[self.reg(o[0])] != r[self.reg(o[1])]; target = o[2]
            elif op == 'beqz':
                taken = r[self.reg(o[0])] == 0; target = o[1]
            elif op == 'bnez':
                taken = r[self.reg(o[0])] != 0; target = o[1]
            elif op == 'bgez':
                taken = s32(r[self.reg(o[0])]) >= 0; target = o[1]
            elif op == 'bltz':
                taken = s32(r[self.reg(o[0])]) < 0; target = o[1]
            elif op == 'bgtz':
                taken = s32(r[self.reg(o[0])]) > 0; target = o[1]
            elif op == 'blez':
                taken = s32(r[self.reg(o[0])]) <= 0; target = o[1]
            elif op == 'bgezal':
                taken = s32(r[self.reg(o[0])]) >= 0; target = o[1]; link = pc + 2
            elif op == 'j':
                taken = True; target = o[0]
            elif op == 'jal':
                taken = True; target = o[0]; link = pc + 2
            elif op == 'jr':
                taken = True; target = None
            if op == 'jr':
                dest = r[self.reg(o[0])]
                if dest > (1 << 31):
                    dest = s32(dest)
            else:
                dest = self.code_index(target) if taken else None
            if link is not None:
                r[31] = link
            self.step_plain(pc + 1)  # delay slot
            return dest if taken else pc + 2
        self.step_plain(pc)
        return nxt

    def step_plain(self, pc):
        op, o = self.ins[pc]
        r = self.r
        R = self.reg
        if op == 'nop':
            return
        if op in ('addu', 'add'):
            self.setr(R(o[0]), r[R(o[1])] + r[R(o[2])])
        elif op in ('subu', 'sub'):
            self.setr(R(o[0]), r[R(o[1])] - r[R(o[2])])
        elif op in ('addiu', 'addi'):
            self.setr(R(o[0]), r[R(o[1])] + int(o[2], 0))
        elif op == 'and':
            self.setr(R(o[0]), r[R(o[1])] & r[R(o[2])])
        elif op == 'or':
            self.setr(R(o[0]), r[R(o[1])] | r[R(o[2])])
        elif op == 'xor':
            self.setr(R(o[0]), r[R(o[1])] ^ r[R(o[2])])
        elif op == 'andi':
            self.setr(R(o[0]), r[R(o[1])] & (int(o[2], 0) & 0xFFFF))
        elif op == 'ori':
            self.setr(R(o[0]), r[R(o[1])] | (int(o[2], 0) & 0xFFFF))
        elif op == 'lui':
            self.setr(R(o[0]), (int(o[1], 0) & 0xFFFF) << 16)
        elif op == 'slt':
            self.setr(R(o[0]), 1 if s32(r[R(o[1])]) < s32(r[R(o[2])]) else 0)
        elif op == 'slti':
            self.setr(R(o[0]), 1 if s32(r[R(o[1])]) < int(o[2], 0) else 0)
        elif op == 'sltu':
            self.setr(R(o[0]), 1 if r[R(o[1])] < r[R(o[2])] else 0)
        elif op == 'sll':
            self.setr(R(o[0]), r[R(o[1])] << (int(o[2], 0) & 31))
        elif op == 'srl':
            self.setr(R(o[0]), r[R(o[1])] >> (int(o[2], 0) & 31))
        elif op == 'sra':
            self.setr(R(o[0]), s32(r[R(o[1])]) >> (int(o[2], 0) & 31))
        elif op == 'sllv':
            self.setr(R(o[0]), r[R(o[1])] << (r[R(o[2])] & 31))
        elif op == 'srlv':
            self.setr(R(o[0]), r[R(o[1])] >> (r[R(o[2])] & 31))
        elif op == 'negu':
            self.setr(R(o[0]), -r[R(o[1])])
        elif op == 'la':
            self.setr(R(o[0]), self.val(o[1]))
        elif op == 'lw':
            self.setr(R(o[0]), self.rd(self.mem_ref(o[1]), 4, False))
        elif op == 'lh':
            self.setr(R(o[0]), self.rd(self.mem_ref(o[1]), 2, True))
        elif op == 'lhu':
            self.setr(R(o[0]), self.rd(self.mem_ref(o[1]), 2, False))
        elif op == 'lb':
            self.setr(R(o[0]), self.rd(self.mem_ref(o[1]), 1, True))
        elif op == 'lbu':
            self.setr(R(o[0]), self.rd(self.mem_ref(o[1]), 1, False))
        elif op == 'lwl':
            a = self.mem_ref(o[1]); k = a & 3; sh = (3 - k) * 8
            w = self.rd(a & ~3, 4, False)
            self.setr(R(o[0]), (w << sh) | (r[R(o[0])] & ((1 << sh) - 1)))
        elif op == 'lwr':
            a = self.mem_ref(o[1]); k = a & 3; sh = k * 8
            w = self.rd(a & ~3, 4, False)
            keep = (M32 << (32 - sh)) & M32 if sh else 0
            self.setr(R(o[0]), (w >> sh) | (r[R(o[0])] & keep))
        elif op == 'swl':
            a = self.mem_ref(o[1]); k = a & 3; v = r[R(o[0])]
            for j in range(k + 1):
                self.mem[a - j] = (v >> (24 - 8 * j)) & 0xFF
        elif op == 'swr':
            a = self.mem_ref(o[1]); k = a & 3; v = r[R(o[0])]
            for j in range(4 - k):
                self.mem[a + j] = (v >> (8 * j)) & 0xFF
        elif op == 'sw':
            self.wr(self.mem_ref(o[1]), 4, r[R(o[0])])
        elif op == 'sh':
            self.wr(self.mem_ref(o[1]), 2, r[R(o[0])])
        elif op == 'sb':
            self.wr(self.mem_ref(o[1]), 1, r[R(o[0])])
        else:
            raise NotImplementedError(op + ' ' + ','.join(o))
