#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Annotating disassembler for DrayBoot (U-Boot 1.1.5, MIPS32 BE, PIC, linked at 0xA0400000).

GOT starts at _gp = 0xA041EF50 (gp-relative offsets are positive; U-Boot 1.1.x
linker script puts _gp at __got_start). 0x133 GOT entries.

usage: dis.py BIN START END            disassemble [START,END) with annotations
       dis.py BIN --xref ADDR [ADDR..]  find code computing these addresses
       dis.py BIN --calls FUNC          find calls to FUNC (via GOT)
"""
import sys, struct, capstone

BASE = 0xA0400000
GP = 0xA041EF50
NGOT = 0x133

d = open(sys.argv[1], 'rb').read()
END = BASE + len(d)
got = [struct.unpack('>I', d[GP - BASE + 4 * i:GP - BASE + 4 * i + 4])[0] for i in range(NGOT)]
md = capstone.Cs(capstone.CS_ARCH_MIPS, capstone.CS_MODE_MIPS32 | capstone.CS_MODE_BIG_ENDIAN)
md.detail = False
md.skipdata = True


def cstr(a):
    if not (BASE <= a < END):
        return None
    o = a - BASE
    e = d.find(b'\0', o, o + 200)
    if e < 0:
        return None
    s = d[o:e]
    if len(s) >= 2 and all(32 <= c < 127 or c in (9, 10, 13) for c in s):
        return s.decode().encode('unicode_escape').decode()
    return None


def walk(start, end):
    """yield (insn, annotation, computed_value)"""
    regs = {}
    for i in md.disasm(d[start - BASE:end - BASE], start):
        ops = [x.strip() for x in i.op_str.split(',')] if i.op_str else []
        ann = ''
        val = None
        m = i.mnemonic
        try:
            if m == 'lw' and len(ops) == 2 and ops[1].endswith('($gp)'):
                off = int(ops[1][:-5], 0)
                idx = off // 4
                if 0 <= idx < NGOT:
                    val = got[idx]
                    regs[ops[0]] = val
                    s = cstr(val)
                    ann = 'GOT[%#x]=%#x' % (off, val) + (' "%s"' % s if s else '')
            elif m == 'lui':
                regs[ops[0]] = (int(ops[1], 0) << 16) & 0xffffffff
                val = regs[ops[0]]
            elif m in ('addiu', 'addi') and ops[1] in regs:
                val = (regs[ops[1]] + int(ops[2], 0)) & 0xffffffff
                regs[ops[0]] = val
                s = cstr(val)
                ann = '=%#x' % val + (' "%s"' % s if s else '')
            elif m == 'ori' and ops[1] in regs:
                val = regs[ops[1]] | int(ops[2], 0)
                regs[ops[0]] = val
                ann = '=%#x' % val
            elif m == 'move' and ops[1] in regs:
                regs[ops[0]] = regs[ops[1]]
            elif m in ('jalr',) and '$t9' in i.op_str and '$t9' in regs:
                ann = 'call %#x' % regs['$t9']
            elif ops and ops[0] in regs and m not in ('sw', 'sb', 'sh', 'beq', 'bne', 'beqz', 'bnez', 'bgez', 'bltz', 'blez', 'bgtz', 'jr'):
                del regs[ops[0]]
        except ValueError:
            pass
        yield i, ann, val


def main():
    a = sys.argv[2:]
    if a[0] == '--xref':
        targets = {int(x, 0) for x in a[1:]}
        for i, ann, val in walk(BASE, GP):
            if val in targets:
                print('%#x: %s %s ; %s' % (i.address, i.mnemonic, i.op_str, ann))
        return
    if a[0] == '--calls':
        f = int(a[1], 0)
        for i, ann, val in walk(BASE, GP):
            if ann.startswith('GOT') and val == f:
                print('%#x: %s %s' % (i.address, i.mnemonic, i.op_str))
        # also direct jal/bal
        for i in md.disasm(d[:GP - BASE], BASE):
            if i.mnemonic in ('jal', 'bal') and int(i.op_str, 0) == f:
                print('%#x: %s %s' % (i.address, i.mnemonic, i.op_str))
        return
    s, e = int(a[0], 0), int(a[1], 0)
    for i, ann, val in walk(s, e):
        print('%08x: %08x  %-7s %-28s %s' % (i.address, struct.unpack('>I', i.bytes)[0], i.mnemonic, i.op_str, ('; ' + ann) if ann else ''))


main()
