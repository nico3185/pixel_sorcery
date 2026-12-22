#!/usr/bin/env python3
"""TLCS-900/H instruction decoder (the Neo Geo Pocket Color's main CPU), for the NGPC recompiler.

decode(mem, addr) -> Insn: the instruction's length, its handler (the semantic operation, named after the
group it belongs to: sng*, src*, dst*, reg*), the decoder state a TLCS-900/H core has when it executes it
(first/second opcode bytes, operand size, the 3-bit R field, the extended register code, the addressing
mode and its operands, immediates), its cost in states as the reference core counts them, its control flow,
and a mnemonic.

Encoding (Toshiba TLCS-900/H; the layout every TLCS-900/H core shares):
  00-7F   single-byte opcodes (+ immediates): NOP, PUSH/POP, LD r,#, JR/JRL cc, JP/CALL #16/#24, CALR...
  80-BF   memory operand (XWA..XSP) or (XWA..XSP+d8): 80 byte source, 90 word, A0 long, B0 destination
  C0-C5   memory operand (#8) (#16) (#24) (r32 / r32+d16 / r32+r8 / r32+r16) (-r32) (r32+); C0 byte, D0 word,
          E0 long, F0 destination
  C7/D7/E7  register by extended code (+1 byte); C8-CF/D8-DF/E8-EF register r (W,A,B,C,D,E,H,L / WA..SP /
          XWA..XSP), then the second opcode byte
  F7 LDX, F8-FF SWI n
Verified against the reference's executed-code map (validate_decoder.py): lengths and state counts.
"""

import struct

CC = ['F', 'LT', 'LE', 'ULE', 'OV', 'MI', 'Z', 'C', 'T', 'GE', 'GT', 'UGT', 'NOV', 'PL', 'NZ', 'NC']
R8 = ['W', 'A', 'B', 'C', 'D', 'E', 'H', 'L']
R16 = ['WA', 'BC', 'DE', 'HL', 'IX', 'IY', 'IZ', 'SP']
R32 = ['XWA', 'XBC', 'XDE', 'XHL', 'XIX', 'XIY', 'XIZ', 'XSP']
# extended register code of register r in the C8-CF/D8-DF/E8-EF forms (reg_B / reg_W / reg_L)
RCODE_B = [0xE1, 0xE0, 0xE5, 0xE4, 0xE9, 0xE8, 0xED, 0xEC]
RCODE_WL = [0xE0, 0xE4, 0xE8, 0xEC, 0xF0, 0xF4, 0xF8, 0xFC]


def rcode_name(code, size):
    """Name of an extended register code (current bank E0-EF, XIX.. F0-FF, previous bank D0-DF, banks 00-3F)."""
    if code >= 0xE0 or 0xD0 <= code < 0xE0:
        base = 'X' if code >= 0xF0 else ''
        prev = "'" if code < 0xE0 else ''
        i = (code >> 2) & 3 if code < 0xF0 else 4 + ((code >> 2) & 3)
        if size == 2:
            return R32[i] + prev
        if size == 1:
            return (R16[i] if code & 2 == 0 else 'Q' + R16[i]) + prev
        if i < 4:
            names = [['A', 'W', 'QA', 'QW'], ['C', 'B', 'QC', 'QB'], ['E', 'D', 'QE', 'QD'], ['L', 'H', 'QL', 'QH']][i]
            return names[code & 3] + prev
        return '%s%s%d' % (R16[i], 'L' if code & 1 == 0 else 'H', code & 2) + prev
    if code < 0x40:
        return 'r%02X' % code
    return 'r?%02X' % code


SINGLE = {
    0x00: ('sngNOP', 0, 2), 0x01: ('sngNORMAL', 0, 4), 0x02: ('sngPUSHSR', 0, 4), 0x03: ('sngPOPSR', 0, 6),
    0x04: ('sngMAX', 0, 4), 0x05: ('sngHALT', 0, 8), 0x06: ('sngEI', 1, 5), 0x07: ('sngRETI', 0, 12),
    0x08: ('sngLD8_8', 2, 5), 0x09: ('sngPUSH8', 1, 4), 0x0A: ('sngLD8_16', 3, 6), 0x0B: ('sngPUSH16', 2, 5),
    0x0C: ('sngINCF', 0, 2), 0x0D: ('sngDECF', 0, 2), 0x0E: ('sngRET', 0, 9), 0x0F: ('sngRETD', 2, 9),
    0x10: ('sngRCF', 0, 2), 0x11: ('sngSCF', 0, 2), 0x12: ('sngCCF', 0, 2), 0x13: ('sngZCF', 0, 2),
    0x14: ('sngPUSHA', 0, 3), 0x15: ('sngPOPA', 0, 4), 0x16: ('sngEX', 0, 2), 0x17: ('sngLDF', 1, 2),
    0x18: ('sngPUSHF', 0, 3), 0x19: ('sngPOPF', 0, 4), 0x1A: ('sngJP16', 2, 7), 0x1B: ('sngJP24', 3, 7),
    0x1C: ('sngCALL16', 2, 12), 0x1D: ('sngCALL24', 3, 12), 0x1E: ('sngCALR', 2, 12), 0x1F: ('iBIOSHLE', 0, 8),
}

# src group (memory source/operand): second byte -> handler, extra immediate bytes by size, states by size
def _src_table():
    t = {}
    t[0x04] = ('srcPUSH', 0, (7, 7, None))
    t[0x06] = ('srcRLD', 0, (12, 12, 12))
    t[0x07] = ('srcRRD', 0, (12, 12, 12))
    for s, n in zip(range(0x10, 0x18), ['LDI', 'LDIR', 'LDD', 'LDDR', 'CPI', 'CPIR', 'CPD', 'CPDR']):
        t[s] = ('src' + n, 0, None)
    t[0x19] = ('srcLD16m', 2, (8, 8, None))
    for s in range(0x20, 0x28): t[s] = ('srcLD', 0, (4, 4, 6))
    for s in range(0x30, 0x38): t[s] = ('srcEX', 0, (6, 6, None))
    for i, n in enumerate(['ADDi', 'ADCi', 'SUBi', 'SBCi', 'ANDi', 'XORi', 'ORi']):
        t[0x38 + i] = ('src' + n, 'imm', (7, 8, None))
    t[0x3F] = ('srcCPi', 'imm', (6, 6, None))
    for s in range(0x40, 0x48): t[s] = ('srcMUL', 0, (18, 26, None))
    for s in range(0x48, 0x50): t[s] = ('srcMULS', 0, (18, 26, None))
    for s in range(0x50, 0x58): t[s] = ('srcDIV', 0, (22, 30, None))
    for s in range(0x58, 0x60): t[s] = ('srcDIVS', 0, (24, 32, None))
    for s in range(0x60, 0x68): t[s] = ('srcINC', 0, (6, 6, 6))
    for s in range(0x68, 0x70): t[s] = ('srcDEC', 0, (6, 6, 6))
    for i, n in enumerate(['RLC', 'RRC', 'RL', 'RR', 'SLA', 'SRA', 'SLL', 'SRL']):
        t[0x78 + i] = ('src' + n, 0, (8, 8, 8))
    ops = ['ADD', 'ADC', 'SUB', 'SBC', 'AND', 'XOR', 'OR', 'CP']
    for i, n in enumerate(ops):
        for r in range(8):
            t[0x80 + i * 16 + r] = ('src%sRm' % n, 0, (4, 4, 6))
            t[0x88 + i * 16 + r] = ('src%smR' % n, 0, (6, 6, 6) if n == 'CP' else (6, 6, 10))
    return t


def _dst_table():
    t = {0x00: ('DST_dstLDBi', 1, 5), 0x02: ('DST_dstLDWi', 2, 6), 0x04: ('DST_dstPOPB', 0, 6),
         0x06: ('DST_dstPOPW', 0, 6), 0x14: ('DST_dstLDBm16', 2, 8), 0x16: ('DST_dstLDWm16', 2, 8)}
    for r in range(8):
        t[0x20 + r] = ('DST_dstLDAW', 0, 4)
        t[0x30 + r] = ('DST_dstLDAL', 0, 4)
        t[0x40 + r] = ('DST_dstLDBR', 0, 4)
        t[0x50 + r] = ('DST_dstLDWR', 0, 4)
        t[0x60 + r] = ('DST_dstLDLR', 0, 6)
        for base, n, c in [(0x80, 'ANDCF', 8), (0x88, 'ORCF', 8), (0x90, 'XORCF', 8), (0x98, 'LDCF', 8),
                           (0xA0, 'STCF', 8), (0xA8, 'TSET', 10), (0xB0, 'RES', 8), (0xB8, 'SET', 8),
                           (0xC0, 'CHG', 8), (0xC8, 'BIT', 8)]:
            t[base + r] = ('DST_dst' + n, 0, c)
    for i, n in enumerate(['ANDCFA', 'ORCFA', 'XORCFA', 'LDCFA', 'STCFA']):
        t[0x28 + i] = ('DST_dst' + n, 0, 8)
    for c in range(16):
        t[0xD0 + c] = ('DST_dstJP', 0, None)
        t[0xE0 + c] = ('DST_dstCALL', 0, None)
        t[0xF0 + c] = ('DST_dstRET', 0, None)
    return t


def _reg_table():
    """second byte -> (handler, immediate kind, states by size (B, W, L))"""
    t = {0x03: ('regLDi', 'imm', (4, 4, 6)), 0x04: ('regPUSH', 0, (5, 5, 7)), 0x05: ('regPOP', 0, (6, 6, 8)),
         0x06: ('regCPL', 0, (4, 4, 4)), 0x07: ('regNEG', 0, (5, 5, 5)),
         0x08: ('regMULi', 'imm', (18, 26, None)), 0x09: ('regMULSi', 'imm', (18, 26, None)),
         0x0A: ('regDIVi', 'imm', (22, 30, None)), 0x0B: ('regDIVSi', 'imm', (24, 32, None)),
         0x0C: ('regLINK', 2, (10, 10, 10)), 0x0D: ('regUNLK', 0, (8, 8, 8)),
         0x0E: ('regBS1F', 0, None), 0x0F: ('regBS1B', 0, None),
         0x10: ('regDAA', 0, (6, 6, 6)), 0x12: ('regEXTZ', 0, (4, 4, 4)), 0x13: ('regEXTS', 0, (5, 5, 5)),
         0x14: ('regPAA', 0, (4, 4, 4)), 0x16: ('regMIRR', 0, (4, 4, 4)), 0x19: ('regMULA', 0, (31, 31, 31)),
         0x1C: ('regDJNZ', 1, None),
         0x20: ('regANDCFi', 1, (4, 4, 4)), 0x21: ('regORCFi', 1, (4, 4, 4)), 0x22: ('regXORCFi', 1, (4, 4, 4)),
         0x23: ('regLDCFi', 1, (4, 4, 4)), 0x24: ('regSTCFi', 1, (4, 4, 4)),
         0x28: ('regANDCFA', 0, (4, 4, 4)), 0x29: ('regORCFA', 0, (4, 4, 4)), 0x2A: ('regXORCFA', 0, (4, 4, 4)),
         0x2B: ('regLDCFA', 0, (4, 4, 4)), 0x2C: ('regSTCFA', 0, (4, 4, 4)),
         0x2E: ('regLDCcrr', 1, (8, 8, 8)), 0x2F: ('regLDCrcr', 1, (8, 8, 8)),
         0x30: ('regRES', 1, (4, 4, 4)), 0x31: ('regSET', 1, (4, 4, 4)), 0x32: ('regCHG', 1, (4, 4, 4)),
         0x33: ('regBIT', 1, (4, 4, 4)), 0x34: ('regTSET', 1, (6, 6, 6)),
         0x38: ('regMINC1', 2, (8, 8, 8)), 0x39: ('regMINC2', 2, (8, 8, 8)), 0x3A: ('regMINC4', 2, (8, 8, 8)),
         0x3C: ('regMDEC1', 2, (7, 7, 7)), 0x3D: ('regMDEC2', 2, (7, 7, 7)), 0x3E: ('regMDEC4', 2, (7, 7, 7))}
    for r in range(8):
        t[0x40 + r] = ('regMUL', 0, (18, 26, None))
        t[0x48 + r] = ('regMULS', 0, (18, 26, None))
        t[0x50 + r] = ('regDIV', 0, (22, 30, None))
        t[0x58 + r] = ('regDIVS', 0, (24, 32, None))
        t[0x60 + r] = ('regINC', 0, (4, 4, 4))
        t[0x68 + r] = ('regDEC', 0, (4, 4, 5))
        t[0x80 + r] = ('regADD', 0, (4, 4, 7))
        t[0x88 + r] = ('regLDRr', 0, (4, 4, 4))
        t[0x90 + r] = ('regADC', 0, (4, 4, 7))
        t[0x98 + r] = ('regLDrR', 0, (4, 4, 4))
        t[0xA0 + r] = ('regSUB', 0, (4, 4, 7))
        t[0xA8 + r] = ('regLDr3', 0, (4, 4, 4))
        t[0xB0 + r] = ('regSBC', 0, (4, 4, 7))
        t[0xB8 + r] = ('regEX', 0, (5, 5, 5))
        t[0xC0 + r] = ('regAND', 0, (4, 4, 7))
        t[0xD0 + r] = ('regXOR', 0, (4, 4, 7))
        t[0xD8 + r] = ('regCPr3', 0, (4, 4, None))
        t[0xE0 + r] = ('regOR', 0, (4, 4, 7))
        t[0xF0 + r] = ('regCP', 0, (4, 4, 7))
    for c in range(16):
        t[0x70 + c] = ('regSCC', 0, (6, 6, None))
    for i, n in enumerate(['ADDi', 'ADCi', 'SUBi', 'SBCi', 'ANDi', 'XORi', 'ORi', 'CPi']):
        t[0xC8 + i] = ('reg' + n, 'imm', (4, 4, 7))
    for i, n in enumerate(['RLC', 'RRC', 'RL', 'RR', 'SLA', 'SRA', 'SLL', 'SRL']):
        t[0xE8 + i] = ('reg%si' % n, 1, None)
        t[0xF8 + i] = ('reg%sA' % n, 0, None)
    return t


SRC = _src_table()
DST = _dst_table()
REG = _reg_table()


class Insn:
    __slots__ = ('addr', 'length', 'raw', 'group', 'handler', 'first', 'second', 'size', 'R', 'rcode',
                 'rcode_explicit', 'ea', 'xstates', 'imm', 'imm2', 'states', 'flow', 'target', 'cc', 'valid',
                 'why')

    def __init__(self, addr):
        self.addr = addr
        self.length = 0
        self.raw = b''
        self.group = None
        self.handler = None
        self.first = self.second = None
        self.size = None
        self.R = None
        self.rcode = None
        self.rcode_explicit = False
        self.ea = None          # addressing mode: see _ea()
        self.xstates = 0        # the addressing mode's extra states
        self.imm = None
        self.imm2 = None
        self.states = None      # int, or (taken, not taken) for conditional flow, or None (data dependent)
        self.flow = 'seq'       # seq | jump | cjump | call | ccall | ret | cret | reti | ijump | icall | cijump |
                                # cicall | djnz | bios | swi | halt
        self.target = None
        self.cc = None
        self.valid = True
        self.why = ''

    @property
    def next(self):
        return (self.addr + self.length) & 0xFFFFFF

    def __repr__(self):
        return '%06X %-24s %s' % (self.addr, self.raw.hex(' '), mnemonic(self))


def _ea(b, p, first):
    """The addressing mode of first byte `first` (80-BF, C0-C5, D0-D5, E0-E5, F0-F5) at mem[p...].
    Returns (ea, extra states, bytes consumed). ea: ('r', i, d) regL(i)+d (current bank, 3-bit i);
    ('abs', n); ('rc', code, d) rCodeL(code)+d; ('rcB', code, idx) rCodeL(code)+(int8)rCodeB(idx);
    ('rcW', code, idx) rCodeL(code)+(int16)rCodeW(idx); ('pc', base, d) base+d; ('dec', code, step);
    ('inc', code, step); ('bad', why)"""
    if first < 0xC0:
        i = first & 7
        if first & 8:
            d = b[p] - 256 if b[p] >= 0x80 else b[p]
            return ('r', i, d), 2, 1
        return ('r', i, 0), 0, 0
    m = first & 7
    if m == 0:
        return ('abs', b[p]), 2, 1
    if m == 1:
        return ('abs', b[p] | b[p + 1] << 8), 2, 2
    if m == 2:
        return ('abs', b[p] | b[p + 1] << 8 | b[p + 2] << 16), 3, 3
    if m == 3:
        data = b[p]
        if data == 0x03:
            return ('rcB', b[p + 1], b[p + 2]), 8, 3
        if data == 0x07:
            return ('rcW', b[p + 1], b[p + 2]), 8, 3
        if data == 0x13:
            d = struct.unpack_from('<h', b, p + 1)[0]
            return ('pc', None, d), 8, 3          # base: the address after these 3 bytes (set by decode)
        if data & 3 == 1:
            d = struct.unpack_from('<h', b, p + 1)[0]
            return ('rc', data & 0xFC, d), 5, 3
        return ('rc', data & 0xFC, 0), 5, 1
    if m in (4, 5):
        data = b[p]
        step = [1, 2, 4, None][data & 3]
        if step is None:
            return ('bad', 'inc/dec step 3'), 3, 1
        return ('dec' if m == 4 else 'inc', data & 0xFC, step), 3, 1
    return ('bad', 'mode %d' % m), 0, 0


def decode(b, addr, base=0):
    """Decode the instruction at CPU address `addr`; `b` holds memory from CPU address `base`."""
    ins = Insn(addr)
    p0 = addr - base
    p = p0
    first = b[p]; p += 1
    ins.first = first
    if first < 0x80:
        if first in SINGLE:
            h, n, st = SINGLE[first]
            ins.group = 'sng'; ins.handler = h; ins.states = st
            imm = b[p:p + n]; p += n
            if h in ('sngEI', 'sngLDF', 'sngPUSH8'):
                ins.imm = imm[0]
            elif h == 'sngLD8_8':
                ins.imm, ins.imm2 = imm[0], imm[1]       # (n) <- n
            elif h == 'sngLD8_16':
                ins.imm, ins.imm2 = imm[0], imm[1] | imm[2] << 8
            elif h in ('sngPUSH16', 'sngJP16', 'sngCALL16'):
                ins.imm = imm[0] | imm[1] << 8
            elif h in ('sngJP24', 'sngCALL24'):
                ins.imm = imm[0] | imm[1] << 8 | imm[2] << 16
            elif h in ('sngRETD', 'sngCALR'):
                ins.imm = struct.unpack('<h', imm)[0]
            if h in ('sngJP16', 'sngJP24'):
                ins.flow = 'jump'; ins.target = ins.imm
            elif h in ('sngCALL16', 'sngCALL24'):
                ins.flow = 'call'; ins.target = ins.imm
            elif h == 'sngCALR':
                ins.flow = 'call'; ins.target = (addr + 3 + ins.imm) & 0xFFFFFF
            elif h in ('sngRET', 'sngRETD'):
                ins.flow = 'ret'
            elif h == 'sngRETI':
                ins.flow = 'reti'
            elif h == 'iBIOSHLE':
                ins.flow = 'bios'
            elif h == 'sngHALT':
                ins.flow = 'seq'
        elif 0x20 <= first < 0x28:
            ins.group, ins.handler, ins.states, ins.imm = 'sng', 'sngLDB', 2, b[p]; p += 1
        elif 0x28 <= first < 0x30:
            ins.group, ins.handler, ins.states = 'sng', 'sngPUSHW', 3
        elif 0x30 <= first < 0x38:
            ins.group, ins.handler, ins.states, ins.imm = 'sng', 'sngLDW', 3, b[p] | b[p + 1] << 8; p += 2
        elif 0x38 <= first < 0x40:
            ins.group, ins.handler, ins.states = 'sng', 'sngPUSHL', 5
        elif 0x40 <= first < 0x48:
            ins.group, ins.handler, ins.states = 'sng', 'sngLDL', 5
            ins.imm = struct.unpack_from('<I', b, p)[0]; p += 4
        elif 0x48 <= first < 0x50:
            ins.group, ins.handler, ins.states = 'sng', 'sngPOPW', 4
        elif 0x58 <= first < 0x60:
            ins.group, ins.handler, ins.states = 'sng', 'sngPOPL', 6
        elif 0x60 <= first < 0x70:
            d = b[p] - 256 if b[p] >= 0x80 else b[p]; p += 1
            ins.group, ins.handler, ins.cc, ins.imm = 'sng', 'sngJR', first & 15, d
            ins.target = (addr + 2 + d) & 0xFFFFFF
            ins.states = 8 if ins.cc == 8 else 4 if ins.cc == 0 else (8, 4)
            ins.flow = 'jump' if ins.cc == 8 else 'seq' if ins.cc == 0 else 'cjump'
        elif 0x70 <= first < 0x80:
            d = struct.unpack_from('<h', b, p)[0]; p += 2
            ins.group, ins.handler, ins.cc, ins.imm = 'sng', 'sngJRL', first & 15, d
            ins.target = (addr + 3 + d) & 0xFFFFFF
            ins.states = 8 if ins.cc == 8 else 4 if ins.cc == 0 else (8, 4)
            ins.flow = 'jump' if ins.cc == 8 else 'seq' if ins.cc == 0 else 'cjump'
        else:
            ins.valid = False; ins.why = 'undefined opcode %02X' % first; ins.group = 'sng'; ins.handler = 'e'
        ins.length = p - p0
        ins.raw = bytes(b[p0:p])
        return ins

    if first == 0xF7:
        ins.group, ins.handler, ins.states = 'sng', 'sngLDX', 9
        ins.imm, ins.imm2 = b[p + 1], b[p + 3]; p += 5
        ins.length = p - p0; ins.raw = bytes(b[p0:p])
        return ins
    if first >= 0xF8:
        ins.group, ins.handler, ins.states, ins.imm = 'sng', 'sngSWI', 16, first & 7
        ins.flow = 'swi'
        ins.length = 1; ins.raw = bytes(b[p0:p])
        return ins
    if first in (0xC6, 0xD6, 0xE6, 0xF6):
        ins.valid = False; ins.why = 'undefined opcode %02X' % first; ins.group = 'sng'; ins.handler = 'e'
        ins.length = 1; ins.raw = bytes(b[p0:p])
        return ins

    hi = first & 0xF0
    is_reg = first >= 0xC0 and (first & 0x0F) >= 7 and hi != 0xF0
    if is_reg:
        ins.group = 'reg'
        ins.size = {0xC0: 0, 0xD0: 1, 0xE0: 2}[hi]
        if first & 0x0F == 7:
            ins.rcode = b[p]; p += 1; ins.rcode_explicit = True; ins.xstates = 1
        else:
            ins.rcode = (RCODE_B if ins.size == 0 else RCODE_WL)[first & 7]
    else:
        ea, xs, n = _ea(b, p, first)
        p += n
        if ea[0] == 'pc':
            ea = ('pc', (addr + (p - p0)) & 0xFFFFFF, ea[2])
        ins.ea = ea; ins.xstates = xs
        if ea[0] == 'bad':
            ins.valid = False; ins.why = ea[1]
        if hi in (0xB0, 0xF0):
            ins.group = 'dst'
        else:
            ins.group = 'src'
            ins.size = {0x80: 0, 0x90: 1, 0xA0: 2, 0xC0: 0, 0xD0: 1, 0xE0: 2}[hi]
    second = b[p]; p += 1
    ins.second = second
    ins.R = second & 7
    sz = ins.size
    if ins.group == 'dst':
        if second not in DST:
            ins.valid = False; ins.why = 'undefined dst %02X' % second; ins.handler = 'ed'
        else:
            h, n, st = DST[second]
            ins.handler = h
            if n:
                ins.imm = int.from_bytes(b[p:p + n], 'little'); p += n
            if h == 'DST_dstJP':
                ins.cc = second & 15
                ins.states = 9 if ins.cc == 8 else 6 if ins.cc == 0 else (9, 6)
                ins.flow = 'ijump' if ins.cc == 8 else 'seq' if ins.cc == 0 else 'cijump'
                if ins.ea and ins.ea[0] == 'abs':
                    ins.target = ins.ea[1]
                    ins.flow = {'ijump': 'jump', 'cijump': 'cjump'}.get(ins.flow, ins.flow)
            elif h == 'DST_dstCALL':
                ins.cc = second & 15
                ins.states = 12 if ins.cc == 8 else 6 if ins.cc == 0 else (12, 6)
                ins.flow = 'icall' if ins.cc == 8 else 'seq' if ins.cc == 0 else 'cicall'
                if ins.ea and ins.ea[0] == 'abs':
                    ins.target = ins.ea[1]
                    ins.flow = {'icall': 'call', 'cicall': 'ccall'}.get(ins.flow, ins.flow)
            elif h == 'DST_dstRET':
                ins.cc = second & 15
                ins.states = 12 if ins.cc == 8 else 6 if ins.cc == 0 else (12, 6)
                ins.flow = 'ret' if ins.cc == 8 else 'seq' if ins.cc == 0 else 'cret'
            else:
                ins.states = st
    elif ins.group == 'src':
        if second not in SRC:
            ins.valid = False; ins.why = 'undefined src %02X' % second; ins.handler = 'es'
        else:
            h, n, st = SRC[second]
            ins.handler = h
            if n == 'imm':
                if sz == 2:
                    ins.valid = False; ins.why = '%s long' % h
                else:
                    k = 1 if sz == 0 else 2
                    ins.imm = int.from_bytes(b[p:p + k], 'little'); p += k
            elif n:
                ins.imm = int.from_bytes(b[p:p + n], 'little'); p += n
            if st is None:
                if h in ('srcLDI', 'srcLDD', 'srcLDIR', 'srcLDDR'):
                    ins.states = 10 if h in ('srcLDI', 'srcLDD') else None
                    if sz == 2:
                        ins.valid = False; ins.why = '%s long' % h
                elif h in ('srcCPI', 'srcCPD'):
                    ins.states = 8
                else:
                    ins.states = None
            else:
                ins.states = st[sz]
                if ins.states is None:
                    ins.valid = False; ins.why = '%s long' % h
            if h in ('srcMUL', 'srcMULS', 'srcDIV', 'srcDIVS') and RR_target(ins) == 0x80:
                ins.valid = False; ins.why = '%s target' % h
    else:
        if second not in REG:
            ins.valid = False; ins.why = 'undefined reg %02X' % second; ins.handler = 'er'
        else:
            h, n, st = REG[second]
            ins.handler = h
            if n == 'imm':
                k = [1, 2, 4][sz]
                if h in ('regMULi', 'regMULSi', 'regDIVi', 'regDIVSi') and sz == 2:
                    ins.valid = False; ins.why = '%s long' % h; k = 0
                ins.imm = int.from_bytes(b[p:p + k], 'little'); p += k
            elif n:
                ins.imm = int.from_bytes(b[p:p + n], 'little'); p += n
            if h == 'regDJNZ':
                d = ins.imm - 256 if ins.imm >= 0x80 else ins.imm
                ins.imm = d
                ins.target = (addr + (p - p0) + d) & 0xFFFFFF
                ins.states = (11, 7)
                ins.flow = 'djnz'
                if sz == 2:
                    ins.valid = False; ins.why = 'DJNZ long'
            elif h in ('regBS1F', 'regBS1B'):
                ins.states = None        # the core leaves the state count of the instruction before when found
            elif h.endswith('i') and h[3:-1] in ('RLC', 'RRC', 'RL', 'RR', 'SLA', 'SRA', 'SLL', 'SRL'):
                sa = ins.imm & 15 or 16
                if h[3:-1] in ('SLA', 'SRA', 'SLL', 'SRL'):
                    ins.states = (6 if sz < 2 else 8) + 2 + 2 * (sa - 1)
                else:
                    ins.states = (6 if sz < 2 else 8) + 2 * sa
            elif h.endswith('A') and h[3:-1] in ('RLC', 'RRC', 'RL', 'RR', 'SLA', 'SRA', 'SLL', 'SRL'):
                ins.states = None        # by A
            elif st is not None:
                ins.states = st[sz]
                if ins.states is None:
                    ins.valid = False; ins.why = '%s size %d' % (h, sz)
            if h in ('regMUL', 'regMULS', 'regDIV', 'regDIVS') and RR_target(ins) == 0x80:
                ins.valid = False; ins.why = '%s target' % h
            if h in ('regMULi', 'regMULSi', 'regDIVi', 'regDIVSi') and rr_target(ins) == 0x80:
                ins.valid = False; ins.why = '%s target' % h
            if h in ('regCPL', 'regNEG', 'regPAA', 'regEXTZ', 'regEXTS') and sz == 2 and h in ('regCPL', 'regNEG'):
                ins.valid = False; ins.why = '%s long' % h
            if h in ('regEXTZ', 'regEXTS', 'regPAA') and sz == 0:
                ins.valid = False; ins.why = '%s byte' % h
            if h in ('regSCC', 'regCPr3', 'regDJNZ') and sz == 2:
                ins.valid = False; ins.why = '%s long' % h
            if h in ('regRES', 'regSET', 'regCHG', 'regBIT', 'regTSET', 'regANDCFi', 'regORCFi', 'regXORCFi',
                     'regLDCFi', 'regSTCFi', 'regANDCFA', 'regORCFA', 'regXORCFA', 'regLDCFA', 'regSTCFA') and sz == 2:
                ins.valid = False; ins.why = '%s long' % h
            if h in ('regMINC1', 'regMINC2', 'regMINC4', 'regMDEC1', 'regMDEC2', 'regMDEC4') and sz != 1:
                ins.valid = False; ins.why = '%s not word' % h
            if h == 'regSCC':
                ins.cc = second & 15
    if ins.states is not None and not isinstance(ins.states, tuple):
        ins.states += ins.xstates
    elif isinstance(ins.states, tuple):
        ins.states = tuple(s + ins.xstates for s in ins.states)
    ins.length = p - p0
    ins.raw = bytes(b[p0:p])
    return ins


def rr_target(ins):
    """get_rr_Target: the register pair of MUL/DIV with an immediate (the reg forms), by the first byte"""
    if ins.size == 0 and ins.first == 0xC7:
        return ins.rcode
    f = ins.first & 7; s = ins.size
    tb = {0: (0x80, 0xE0), 1: (0xE0, 0xE4), 2: (0x80, 0xE8), 3: (0xE4, 0xEC), 4: (0x80, 0xF0), 5: (0xE8, 0xF4),
          6: (0x80, 0xF8), 7: (0xEC, 0xFC)}[f]
    return tb[s] if s in (0, 1) else 0x80


def RR_target(ins):
    """get_RR_Target: the register pair of MUL/DIV with a register or memory operand, by the second byte"""
    f = ins.second & 7; s = ins.size
    tb = {0: (0x80, 0xE0), 1: (0xE0, 0xE4), 2: (0x80, 0xE8), 3: (0xE4, 0xEC), 4: (0x80, 0xF0), 5: (0xE8, 0xF4),
          6: (0x80, 0xF8), 7: (0xEC, 0xFC)}[f]
    return tb[s] if s in (0, 1) else 0x80


def ea_text(ea):
    k = ea[0]
    if k == 'r':
        return '(%s%s)' % (R32[ea[1]], '%+d' % ea[2] if ea[2] else '')
    if k == 'abs':
        return '(0x%X)' % ea[1]
    if k == 'rc':
        return '(%s%s)' % (rcode_name(ea[1], 2), '%+d' % ea[2] if ea[2] else '')
    if k == 'rcB':
        return '(%s+%s)' % (rcode_name(ea[1], 2), rcode_name(ea[2], 0))
    if k == 'rcW':
        return '(%s+%s)' % (rcode_name(ea[1], 2), rcode_name(ea[2], 1))
    if k == 'pc':
        return '(0x%06X)' % ((ea[1] + ea[2]) & 0xFFFFFF)
    if k == 'dec':
        return '(-%s:%d)' % (rcode_name(ea[1], 2), ea[2])
    if k == 'inc':
        return '(%s+:%d)' % (rcode_name(ea[1], 2), ea[2])
    return '(?)'


def mnemonic(ins):
    """A readable form (TLCS-900/H assembler syntax, approximately)."""
    h = ins.handler or '?'
    if not ins.valid:
        return 'db %s ; %s' % (ins.raw.hex(), ins.why)
    sz = ins.size
    sfx = {0: '', 1: 'W', 2: 'L', None: ''}[sz]
    regn = lambda r: (R8, R16, R32)[sz][r] if sz is not None else R8[r]
    m = ea_text(ins.ea) if ins.ea else ''
    rc = rcode_name(ins.rcode, sz) if ins.rcode is not None else ''
    if ins.group == 'sng':
        n = h[3:]
        if h == 'sngJR' or h == 'sngJRL':
            return '%s %s,0x%06X' % ('JR' if h == 'sngJR' else 'JRL', CC[ins.cc], ins.target)
        if h in ('sngJP16', 'sngJP24'):
            return 'JP 0x%06X' % ins.imm
        if h in ('sngCALL16', 'sngCALL24', 'sngCALR'):
            return '%s 0x%06X' % ('CALR' if h == 'sngCALR' else 'CALL', ins.target)
        if h == 'sngLDB':
            return 'LD %s,0x%02X' % (R8[ins.first & 7], ins.imm)
        if h == 'sngLDW':
            return 'LD %s,0x%04X' % (R16[ins.first & 7], ins.imm)
        if h == 'sngLDL':
            return 'LD %s,0x%08X' % (R32[ins.first & 7], ins.imm)
        if h == 'sngPUSHW':
            return 'PUSH %s' % R16[ins.first & 7]
        if h == 'sngPUSHL':
            return 'PUSH %s' % R32[ins.first & 7]
        if h == 'sngPOPW':
            return 'POP %s' % R16[ins.first & 7]
        if h == 'sngPOPL':
            return 'POP %s' % R32[ins.first & 7]
        if h == 'sngLD8_8':
            return 'LD (0x%02X),0x%02X' % (ins.imm, ins.imm2)
        if h == 'sngLD8_16':
            return 'LDW (0x%02X),0x%04X' % (ins.imm, ins.imm2)
        if h == 'sngLDX':
            return 'LDX (0x%02X),0x%02X' % (ins.imm, ins.imm2)
        if h == 'sngSWI':
            return 'SWI %d' % ins.imm
        if ins.imm is not None:
            return '%s 0x%X' % (n, ins.imm & 0xFFFFFFFF)
        return n
    if ins.group == 'src':
        n = h[3:]
        if n.endswith('Rm'):
            return '%s %s,%s' % (n[:-2], regn(ins.R), m)
        if n.endswith('mR'):
            return '%s%s %s,%s' % (n[:-2], sfx, m, regn(ins.R))
        if n.endswith('i') and n not in ('LDI', 'CPI'):
            return '%s%s %s,0x%X' % (n[:-1], sfx, m, ins.imm)
        if n == 'LD':
            return 'LD %s,%s' % (regn(ins.R), m)
        if n == 'EX':
            return 'EX %s,%s' % (m, regn(ins.R))
        if n == 'LD16m':
            return 'LD%s (0x%04X),%s' % (sfx, ins.imm, m)
        if n in ('INC', 'DEC'):
            return '%s%s %d,%s' % (n, sfx, ins.R or 8, m)
        return '%s%s %s' % (n, sfx, m)
    if ins.group == 'dst':
        n = h[7:]
        if n in ('JP', 'CALL'):
            return '%s %s,%s' % (n, CC[ins.cc], m)
        if n == 'RET':
            return 'RET %s' % CC[ins.cc]
        if n == 'LDBR':
            return 'LD %s,%s' % (m, R8[ins.R])
        if n == 'LDWR':
            return 'LD %s,%s' % (m, R16[ins.R])
        if n == 'LDLR':
            return 'LD %s,%s' % (m, R32[ins.R])
        if n == 'LDAW':
            return 'LDA %s,%s' % (R16[ins.R], m)
        if n == 'LDAL':
            return 'LDA %s,%s' % (R32[ins.R], m)
        if n in ('LDBi', 'LDWi'):
            return 'LD%s %s,0x%X' % ('W' if n == 'LDWi' else '', m, ins.imm)
        if n in ('LDBm16', 'LDWm16'):
            return 'LD%s %s,(0x%04X)' % ('W' if n == 'LDWm16' else '', m, ins.imm)
        if n in ('POPB', 'POPW'):
            return 'POP%s %s' % ('W' if n == 'POPW' else '', m)
        if n.endswith('A'):
            return '%s A,%s' % (n[:-1], m)
        return '%s %d,%s' % (n, ins.R, m)
    n = h[3:]
    R = regn(ins.R)
    if n in ('ADD', 'ADC', 'SUB', 'SBC', 'AND', 'XOR', 'OR', 'CP', 'LDRr'):
        return '%s %s,%s' % (n.replace('LDRr', 'LD'), R, rc)
    if n == 'LDrR':
        return 'LD %s,%s' % (rc, R)
    if n == 'EX':
        return 'EX %s,%s' % (R, rc)
    if n in ('LDr3', 'CPr3'):
        return '%s %s,%d' % (n[:2], rc, ins.R)
    if n in ('INC', 'DEC'):
        return '%s %d,%s' % (n, ins.R or 8, rc)
    if n == 'SCC':
        return 'SCC %s,%s' % (CC[ins.cc], rc)
    if n == 'DJNZ':
        return 'DJNZ %s,0x%06X' % (rc, ins.target)
    if n in ('MUL', 'MULS', 'DIV', 'DIVS'):
        return '%s %s,%s' % (n, rcode_name(RR_target(ins), sz + 1 if sz < 2 else 2), rc)
    if ins.imm is not None:
        return '%s %s,0x%X' % (n, rc, ins.imm & 0xFFFFFFFF)
    return '%s %s' % (n, rc)


def load_rom(path):
    """The cartridge as the CPU sees it: ROM at 0x200000 (and 0x800000 for the second 2 MB)."""
    data = open(path, 'rb').read()
    return data


class Memory:
    """Bytes at CPU addresses: cartridge at 0x200000, optional RAM image at 0x4000 (code copied to RAM)."""
    def __init__(self, rom, ram=None):
        self.rom = rom
        self.ram = ram

    def window(self, addr):
        if 0x200000 <= addr < 0x200000 + min(len(self.rom), 0x200000):
            return self.rom, 0x200000
        if 0x800000 <= addr < 0x800000 + max(0, len(self.rom) - 0x200000):
            return self.rom[0x200000:], 0x800000
        if self.ram is not None and 0x4000 <= addr < 0x8000:
            return self.ram, 0x4000
        return None, None

    def decode(self, addr):
        b, base = self.window(addr)
        if b is None:
            return None
        pad = bytes(b[addr - base: addr - base + 16]).ljust(16, b'\0')
        return decode(pad, addr, addr)


if __name__ == '__main__':
    import sys
    rom = load_rom(sys.argv[1])
    mem = Memory(rom)
    a = int(sys.argv[2], 16)
    n = int(sys.argv[3]) if len(sys.argv) > 3 else 20
    for _ in range(n):
        i = mem.decode(a)
        print(i, '' if i.states is None else i.states)
        a = i.next
