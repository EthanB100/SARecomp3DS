#!/usr/bin/env python3
"""Minimal SH-4 disassembler for poking at the Sonic Adventure RAM snapshot.

usage: sh4dis.py <ram.bin> <start_hex> <count> [--base 8C000000]
       sh4dis.py <ram.bin> --xref <value_hex>      (find literal-pool words)
"""
import struct
import sys

FREG = ['fr%d' % i for i in range(16)]


def dis(op, pc, r32=None, r16=None):
    n = (op >> 8) & 15
    m = (op >> 4) & 15
    d4 = op & 15
    i8 = op & 0xFF
    s8 = i8 - 256 if i8 & 0x80 else i8
    d12 = op & 0xFFF
    s12 = d12 - 4096 if d12 & 0x800 else d12
    hi = op >> 12
    lo = op & 15
    lo8 = op & 0xFF

    def lit32(disp):
        a = ((pc + 4) & ~3) + disp * 4
        v = r32(a) if r32 else 0
        return '@(%08X) ; =%08X' % (a, v)

    if hi == 0:
        t = {0x02: 'stc sr,r%d', 0x12: 'stc gbr,r%d', 0x22: 'stc vbr,r%d', 0x32: 'stc ssr,r%d',
             0x42: 'stc spc,r%d', 0x03: 'bsrf r%d', 0x23: 'braf r%d', 0x83: 'pref @r%d',
             0x93: 'ocbi @r%d', 0xA3: 'ocbp @r%d', 0xB3: 'ocbwb @r%d', 0xC3: 'movca.l r0,@r%d',
             0x29: 'movt r%d', 0x0A: 'sts mach,r%d', 0x1A: 'sts macl,r%d', 0x2A: 'sts pr,r%d',
             0x3A: 'stc sgr,r%d', 0x5A: 'sts fpul,r%d', 0x6A: 'sts fpscr,r%d', 0xFA: 'stc dbr,r%d'}
        if lo8 in t:
            return t[lo8] % n
        if (op & 0x8F) == 0x82:
            return 'stc r%d_bank,r%d' % ((op >> 4) & 7, n)
        fixed = {0x0008: 'clrt', 0x0018: 'sett', 0x0028: 'clrmac', 0x0038: 'ldtlb', 0x0048: 'clrs',
                 0x0058: 'sets', 0x0009: 'nop', 0x0019: 'div0u', 0x000B: 'rts', 0x001B: 'sleep',
                 0x002B: 'rte'}
        if op in fixed:
            return fixed[op]
        t2 = {4: 'mov.b r%d,@(r0,r%d)', 5: 'mov.w r%d,@(r0,r%d)', 6: 'mov.l r%d,@(r0,r%d)',
              7: 'mul.l r%d,r%d', 12: 'mov.b @(r0,r%d),r%d', 13: 'mov.w @(r0,r%d),r%d',
              14: 'mov.l @(r0,r%d),r%d', 15: 'mac.l @r%d+,@r%d+'}
        if lo in t2:
            return t2[lo] % (m, n)
    if hi == 1:
        return 'mov.l r%d,@(%d,r%d)' % (m, d4 * 4, n)
    if hi == 2:
        t = {0: 'mov.b r%d,@r%d', 1: 'mov.w r%d,@r%d', 2: 'mov.l r%d,@r%d', 4: 'mov.b r%d,@-r%d',
             5: 'mov.w r%d,@-r%d', 6: 'mov.l r%d,@-r%d', 7: 'div0s r%d,r%d', 8: 'tst r%d,r%d',
             9: 'and r%d,r%d', 10: 'xor r%d,r%d', 11: 'or r%d,r%d', 12: 'cmp/str r%d,r%d',
             13: 'xtrct r%d,r%d', 14: 'mulu.w r%d,r%d', 15: 'muls.w r%d,r%d'}
        if lo in t:
            return t[lo] % (m, n)
    if hi == 3:
        t = {0: 'cmp/eq', 2: 'cmp/hs', 3: 'cmp/ge', 4: 'div1', 5: 'dmulu.l', 6: 'cmp/hi', 7: 'cmp/gt',
             8: 'sub', 10: 'subc', 11: 'subv', 12: 'add', 13: 'dmuls.l', 14: 'addc', 15: 'addv'}
        if lo in t:
            return '%s r%d,r%d' % (t[lo], m, n)
    if hi == 4:
        t = {0x00: 'shll', 0x10: 'dt', 0x20: 'shal', 0x01: 'shlr', 0x11: 'cmp/pz', 0x21: 'shar',
             0x04: 'rotl', 0x24: 'rotcl', 0x05: 'rotr', 0x15: 'cmp/pl', 0x25: 'rotcr',
             0x08: 'shll2', 0x18: 'shll8', 0x28: 'shll16', 0x09: 'shlr2', 0x19: 'shlr8', 0x29: 'shlr16',
             0x0B: 'jsr @', 0x1B: 'tas.b @', 0x2B: 'jmp @'}
        if lo8 in t:
            return '%sr%d' % (t[lo8] + ('' if t[lo8].endswith('@') else ' '), n)
        st = {0x02: 'mach', 0x12: 'macl', 0x22: 'pr', 0x32: 'sgr', 0x52: 'fpul', 0x62: 'fpscr', 0xF2: 'dbr',
              0x03: 'sr', 0x13: 'gbr', 0x23: 'vbr', 0x33: 'ssr', 0x43: 'spc'}
        if lo8 in st:
            return 'st%s.l %s,@-r%d' % ('c' if lo8 & 1 or st[lo8] in ('sgr', 'dbr') else 's', st[lo8], n)
        ld = {0x06: 'mach', 0x16: 'macl', 0x26: 'pr', 0x56: 'fpul', 0x66: 'fpscr', 0xF6: 'dbr',
              0x07: 'sr', 0x17: 'gbr', 0x27: 'vbr', 0x37: 'ssr', 0x47: 'spc'}
        if lo8 in ld:
            return 'ld%s.l @r%d+,%s' % ('c' if lo8 & 1 or ld[lo8] == 'dbr' else 's', n, ld[lo8])
        lr = {0x0A: 'lds r%d,mach', 0x1A: 'lds r%d,macl', 0x2A: 'lds r%d,pr', 0x5A: 'lds r%d,fpul',
              0x6A: 'lds r%d,fpscr', 0xFA: 'ldc r%d,dbr', 0x0E: 'ldc r%d,sr', 0x1E: 'ldc r%d,gbr',
              0x2E: 'ldc r%d,vbr', 0x3E: 'ldc r%d,ssr', 0x4E: 'ldc r%d,spc'}
        if lo8 in lr:
            return lr[lo8] % n
        if (op & 0x8F) == 0x83:
            return 'stc.l r%d_bank,@-r%d' % ((op >> 4) & 7, n)
        if (op & 0x8F) == 0x87:
            return 'ldc.l @r%d+,r%d_bank' % (n, (op >> 4) & 7)
        if (op & 0x8F) == 0x8E:
            return 'ldc r%d,r%d_bank' % (n, (op >> 4) & 7)
        if lo == 12:
            return 'shad r%d,r%d' % (m, n)
        if lo == 13:
            return 'shld r%d,r%d' % (m, n)
        if lo == 15:
            return 'mac.w @r%d+,@r%d+' % (m, n)
    if hi == 5:
        return 'mov.l @(%d,r%d),r%d' % (d4 * 4, m, n)
    if hi == 6:
        t = ['mov.b @r%d,r%d', 'mov.w @r%d,r%d', 'mov.l @r%d,r%d', 'mov r%d,r%d', 'mov.b @r%d+,r%d',
             'mov.w @r%d+,r%d', 'mov.l @r%d+,r%d', 'not r%d,r%d', 'swap.b r%d,r%d', 'swap.w r%d,r%d',
             'negc r%d,r%d', 'neg r%d,r%d', 'extu.b r%d,r%d', 'extu.w r%d,r%d', 'exts.b r%d,r%d',
             'exts.w r%d,r%d']
        return t[lo] % (m, n)
    if hi == 7:
        return 'add #%d,r%d' % (s8, n)
    if hi == 8:
        sub = (op >> 8) & 15
        if sub == 0: return 'mov.b r0,@(%d,r%d)' % (d4, m)
        if sub == 1: return 'mov.w r0,@(%d,r%d)' % (d4 * 2, m)
        if sub == 4: return 'mov.b @(%d,r%d),r0' % (d4, m)
        if sub == 5: return 'mov.w @(%d,r%d),r0' % (d4 * 2, m)
        if sub == 8: return 'cmp/eq #%d,r0' % s8
        if sub in (9, 11, 13, 15):
            nm = {9: 'bt', 11: 'bf', 13: 'bt/s', 15: 'bf/s'}[sub]
            return '%s %08X' % (nm, pc + 4 + s8 * 2)
    if hi == 9:
        a = pc + 4 + i8 * 2
        return 'mov.w @(%08X),r%d ; =%04X' % (a, n, r16(a) if r16 else 0)
    if hi == 0xA:
        return 'bra %08X' % (pc + 4 + s12 * 2)
    if hi == 0xB:
        return 'bsr %08X' % (pc + 4 + s12 * 2)
    if hi == 0xC:
        sub = (op >> 8) & 15
        t = {0: 'mov.b r0,@(%d,gbr)' % i8, 1: 'mov.w r0,@(%d,gbr)' % (i8 * 2), 2: 'mov.l r0,@(%d,gbr)' % (i8 * 4),
             3: 'trapa #%d' % i8, 4: 'mov.b @(%d,gbr),r0' % i8, 5: 'mov.w @(%d,gbr),r0' % (i8 * 2),
             6: 'mov.l @(%d,gbr),r0' % (i8 * 4), 7: 'mova @(%08X),r0' % (((pc + 4) & ~3) + i8 * 4),
             8: 'tst #%d,r0' % i8, 9: 'and #%d,r0' % i8, 10: 'xor #%d,r0' % i8, 11: 'or #%d,r0' % i8,
             12: 'tst.b #%d,@(r0,gbr)' % i8, 13: 'and.b #%d,@(r0,gbr)' % i8, 14: 'xor.b #%d,@(r0,gbr)' % i8,
             15: 'or.b #%d,@(r0,gbr)' % i8}
        return t[sub]
    if hi == 0xD:
        return 'mov.l %s,r%d' % (lit32(i8), n)
    if hi == 0xE:
        return 'mov #%d,r%d' % (s8, n)
    if hi == 0xF:
        if op == 0xFBFD: return 'frchg'
        if op == 0xF3FD: return 'fschg'
        if (op & 0xF3FF) == 0xF1FD: return 'ftrv xmtrx,fv%d' % (((op >> 10) & 3) * 4)
        if (op & 0xF1FF) == 0xF0FD: return 'fsca fpul,dr%d' % (n & 14)
        t = {0x0D: 'fsts fpul,fr%d', 0x1D: 'flds fr%d,fpul', 0x2D: 'float fpul,fr%d', 0x3D: 'ftrc fr%d,fpul',
             0x4D: 'fneg fr%d', 0x5D: 'fabs fr%d', 0x6D: 'fsqrt fr%d', 0x7D: 'fsrra fr%d', 0x8D: 'fldi0 fr%d',
             0x9D: 'fldi1 fr%d', 0xAD: 'fcnvsd fpul,dr%d', 0xBD: 'fcnvds dr%d,fpul'}
        if lo8 in t:
            return t[lo8] % n
        if lo8 == 0xED:
            return 'fipr fv%d,fv%d' % ((op >> 6) & 0xC, (op >> 8) & 0xC)
        t2 = {0: 'fadd fr%d,fr%d', 1: 'fsub fr%d,fr%d', 2: 'fmul fr%d,fr%d', 3: 'fdiv fr%d,fr%d',
              4: 'fcmp/eq fr%d,fr%d', 5: 'fcmp/gt fr%d,fr%d', 6: 'fmov.s @(r0,r%d),fr%d',
              7: 'fmov.s fr%d,@(r0,r%d)', 8: 'fmov.s @r%d,fr%d', 9: 'fmov.s @r%d+,fr%d',
              10: 'fmov.s fr%d,@r%d', 11: 'fmov.s fr%d,@-r%d', 12: 'fmov fr%d,fr%d', 14: 'fmac fr0,fr%d,fr%d'}
        if lo in t2:
            return t2[lo] % (m, n)
    return '.word 0x%04X' % op


def main():
    path = sys.argv[1]
    data = open(path, 'rb').read()
    base = 0x8C000000
    if '--base' in sys.argv:
        base = int(sys.argv[sys.argv.index('--base') + 1], 16)

    def r32(a):
        o = (a - base) & 0xFFFFFF
        return struct.unpack_from('<I', data, o)[0]

    def r16(a):
        o = (a - base) & 0xFFFFFF
        return struct.unpack_from('<H', data, o)[0]

    if sys.argv[2] == '--xref':
        val = int(sys.argv[3], 16)
        for o in range(0, len(data) - 3, 4):
            if struct.unpack_from('<I', data, o)[0] == val:
                print('%08X' % (base + o))
        return
    start = int(sys.argv[2], 16)
    count = int(sys.argv[3])
    pc = start
    for _ in range(count):
        op = r16(pc)
        print('%08X  %04X  %s' % (pc, op, dis(op, pc, r32, r16)))
        pc += 2


if __name__ == '__main__':
    main()
