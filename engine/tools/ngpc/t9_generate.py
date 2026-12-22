#!/usr/bin/env python3
"""TLCS-900/H -> C: the Neo Geo Pocket Color recompiler (analyzer + translator).

    python3 t9_generate.py rom.ngc -o src/recomp -c recomp.json [--list listing.txt]

Analysis: from the seeds (recomp.json "seeds": function entries - the cartridge's start address, call targets,
interrupt handlers and computed-jump targets the reference tracer saw, ngp_seeds.py), each function is every
instruction reachable from its entry by fall-through and jumps; a call target is a function of its own, a jump to
another function's entry is a tail call.

Translation: one C function per entry, one statement per instruction, written against ngpc/t9.h: the machine
state of the reference core (pc, sr, gprBank, gpr...), loadX/storeX, t9_tick(states) after each instruction (the
hardware advances as on the reference, so interrupts are taken at the same instruction boundaries; t9_irq runs
the handler there), calls through T9_CALL, returns as T9_RET, jumps out as T9_TAIL. The state counts are the
reference core's (validate_decoder.py). An instruction the translator does not handle is left to the core
(t9_interp_one, oracle build only) and listed in the "interp" count.

The output is derived from the ROM: it belongs in the title's gitignored build tree, never in a repository.
"""
import re
import argparse
import json
import os
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tlcs900_decode import Memory, mnemonic, rr_target, RR_target, CC

T = {0: 'uint8_t', 1: 'uint16_t', 2: 'uint32_t'}
LD = {0: 'loadB', 1: 'loadW', 2: 'loadL'}
ST = {0: 'storeB', 1: 'storeW', 2: 'storeL'}
BITS = {0: 8, 1: 16, 2: 32}
SX = {0: '8', 1: '16', 2: '32'}
CONVERTED = set()          # (addr, length) of every instruction emitted as C


def reg(sz, i):
    """3-bit register field of the current bank"""
    if sz == 0:
        return 'RB(%d)' % i
    if sz == 1:
        return 'RW0(%d)' % i if i < 4 else 'RW1(%d)' % i
    return 'RL0(%d)' % i if i < 4 else 'RL1(%d)' % i


def rc(sz, code):
    """extended register code as a C lvalue"""
    if code >= 0xF0 or 0xE0 <= code < 0xF0 or code < 0x40:
        if code >= 0xF0:
            base = 'gpr[%d]' % ((code >> 2) & 3)
        elif code >= 0xE0:
            base = 'gprBank[statusRFP][%d]' % ((code >> 2) & 3)
        else:
            base = 'gprBank[%d][%d]' % (code >> 4, (code >> 2) & 3)
        if sz == 2:
            return base
        if sz == 1:
            return '((uint16_t *)&%s)[%d]' % (base, (code >> 1) & 1)
        return '((uint8_t *)&%s)[%d]' % (base, code & 3)
    return {0: 'RCB(0x%02X)', 1: 'RCW(0x%02X)', 2: 'RCL(0x%02X)'}[sz] % code


def ea_code(ea):
    """(statements, address expression) of an addressing mode"""
    k = ea[0]
    if k == 'r':
        r = reg(2, ea[1])
        return '', ('(%s + %d)' % (r, ea[2]) if ea[2] else r)
    if k == 'abs':
        return '', '0x%X' % ea[1]
    if k == 'rc':
        r = rc(2, ea[1])
        return '', ('(%s + %d)' % (r, ea[2]) if ea[2] else r)
    if k == 'rcB':
        return '', '(%s + (int8_t)%s)' % (rc(2, ea[1]), rc(0, ea[2]))
    if k == 'rcW':
        return '', '(%s + (int16_t)%s)' % (rc(2, ea[1]), rc(1, ea[2]))
    if k == 'pc':
        return '', '0x%X' % ((ea[1] + ea[2]) & 0xFFFFFFFF)
    if k == 'dec':
        r = rc(2, ea[1])
        return '%s -= %d; ' % (r, ea[2]), None
    if k == 'inc':
        return '', None
    raise ValueError(ea)


def with_ea(ins, body):
    """wrap `body` (uses `ea`) with the addressing mode's computation, in the core's order (mode first)"""
    ea = ins.ea
    if ea[0] == 'dec':
        r = rc(2, ea[1])
        return '{ %s -= %d; uint32_t ea = %s; %s }' % (r, ea[2], r, body)
    if ea[0] == 'inc':
        r = rc(2, ea[1])
        return '{ uint32_t ea = %s; %s += %d; %s }' % (r, r, ea[2], body)
    _, e = ea_code(ea)
    return '{ uint32_t ea = %s; %s }' % (e, body)


ALU = {'ADD': 'add', 'ADC': 'adc', 'SUB': 'sub', 'SBC': 'sbc'}


def alu_expr(op, sz, d, s):
    """value of `d op s` with flags; None for CP (flags only: the caller discards)"""
    n = SX[sz]
    if op in ALU:
        return 't9_%s%s(%s, %s)' % (ALU[op], n, d, s)
    if op == 'CP':
        return 't9_sub%s(%s, %s)' % (n, d, s)
    c = {'AND': '&', 'OR': '|', 'XOR': '^'}[op]
    return 't9_logic%s((%s)(%s %s %s), %d)' % (n, T[sz], d, c, s, 1 if op == 'AND' else 0)


def body_src(ins):
    """semantics of a memory-operand (src group) instruction: (C body, dynamic states expr or None)"""
    h = ins.handler[3:]
    sz = ins.size
    R = ins.R
    if h == 'PUSH':
        return with_ea(ins, 'push%s(%s(ea));' % (SX[sz], LD[sz])), None
    if h in ('RLD', 'RRD'):
        if h == 'RLD':
            b = ('uint8_t al = RB(1) & 0xF, m = loadB(ea); RB(1) = (RB(1) & 0xF0) | (m >> 4); '
                 'storeB(ea, (uint8_t)(((m & 0x0F) << 4) | al));')
        else:
            b = ('uint8_t al = (uint8_t)((RB(1) & 0xF) << 4), m = loadB(ea); RB(1) = (RB(1) & 0xF0) | (m & 0x0F); '
                 'storeB(ea, (uint8_t)(al | (m >> 4)));')
        b += ' SETF(FS, RB(1) & 0x80); SETF(FZ, RB(1) == 0); sr &= ~(FH | FN); SETF(FV, t9_parity8(RB(1)));'
        return with_ea(ins, b), None
    if h in ('LDI', 'LDIR', 'LDD', 'LDDR'):
        d, s = (4, 5) if (ins.first & 0xF) == 5 else (2, 3)
        dr, sr_ = reg(2, d), reg(2, s)
        op = '+=' if h.startswith('LDI') else '-='
        step = 1 if sz == 0 else 2
        one = '%s(%s, %s(%s)); %s %s %d; %s %s %d; RW0(1)--; SETF(FV, RW0(1));' % (
            ST[sz], dr, LD[sz], sr_, dr, op, step, sr_, op, step)
        if h in ('LDI', 'LDD'):
            return '{ %s sr &= ~(FH | FN); }' % one, None
        return ('{ st = 10; do { %s st += 14; } while (FLAGV); sr &= ~(FH | FN); }' % one), 'st'
    if h in ('CPI', 'CPIR', 'CPD', 'CPDR'):
        r = reg(2, ins.first & 7)
        op = '+=' if h.startswith('CPI') else '-='
        if sz == 0:
            one = 't9_sub8(RB(1), loadB(%s)); %s %s 1;' % (r, r, op)
        else:
            one = 't9_sub16(RW0(0), loadW(%s)); %s %s 2;' % (r, r, op)
        one += ' RW0(1)--; SETF(FV, RW0(1));'
        if h in ('CPI', 'CPD'):
            return '{ %s }' % one, None
        return '{ st = 10; do { %s st += 14; } while (FLAGV && !FLAGZ); }' % one, 'st'
    if h == 'LD16m':
        return with_ea(ins, '%s(0x%X, %s(ea));' % (ST[sz], ins.imm, LD[sz])), None
    if h == 'LD':
        return with_ea(ins, '%s = %s(ea);' % (reg(sz, R), LD[sz])), None
    if h == 'EX':
        r = reg(sz, R)
        return with_ea(ins, '%s t = %s; %s = %s(ea); %s(ea, t);' % (T[sz], r, r, LD[sz], ST[sz])), None
    if h in ('ADDi', 'ADCi', 'SUBi', 'SBCi', 'ANDi', 'XORi', 'ORi', 'CPi'):
        op = h[:-1]
        e = alu_expr(op, sz, '%s(ea)' % LD[sz], '0x%X' % ins.imm)
        if op == 'CP':
            return with_ea(ins, '%s;' % e), None
        return with_ea(ins, '%s(ea, %s);' % (ST[sz], e)), None
    if h in ('MUL', 'MULS', 'DIV', 'DIVS'):
        t = RR_target(ins)
        if sz == 0:
            tgt = rc(1, t)
            if h == 'MUL':
                b = '%s = (uint16_t)((%s & 0xFF) * loadB(ea));' % (tgt, tgt)
            elif h == 'MULS':
                b = '%s = (uint16_t)((int8_t)(%s & 0xFF) * (int8_t)loadB(ea));' % (tgt, tgt)
            elif h == 'DIV':
                b = '%s = t9_div8(%s, loadB(ea));' % (tgt, tgt)
            else:
                b = '%s = t9_divs8((int16_t)%s, (int8_t)loadB(ea));' % (tgt, tgt)
        else:
            tgt = rc(2, t)
            if h == 'MUL':
                b = '%s = (uint32_t)((%s & 0xFFFF) * loadW(ea));' % (tgt, tgt)
            elif h == 'MULS':
                b = '%s = (uint32_t)((int16_t)(%s & 0xFFFF) * (int16_t)loadW(ea));' % (tgt, tgt)
            elif h == 'DIV':
                b = '%s = t9_div16(%s, loadW(ea));' % (tgt, tgt)
            else:
                b = '%s = t9_divs16((int32_t)%s, (int16_t)loadW(ea));' % (tgt, tgt)
        return with_ea(ins, b), None
    if h in ('INC', 'DEC'):
        v = R or 8
        if sz == 2:
            return '{ }', None
        return with_ea(ins, '%s(ea, t9_%s%s(%s(ea), %d));' % (ST[sz], h.lower(), SX[sz], LD[sz], v)), None
    if h in ('RLC', 'RRC', 'RL', 'RR', 'SLA', 'SRA', 'SLL', 'SRL'):
        if sz == 2:
            return ('{ sr &= ~(FH | FN); }' if h not in ('RL', 'RR') else '{ }'), None
        tp, top = T[sz], ('0x80' if sz == 0 else '0x8000')
        szp = 't9_szp%s' % SX[sz]
        b = '%s d = %s(ea), r; ' % (tp, LD[sz])
        if h == 'RLC':
            b += 'SETF(FC, d & %s); r = (%s)(d << 1); if (FLAGC) r |= 1;' % (top, tp)
        elif h == 'RRC':
            b += 'SETF(FC, d & 1); r = (%s)(d >> 1); if (FLAGC) r |= %s;' % (tp, top)
        elif h == 'RL':
            b += 'int c = FLAGC; SETF(FC, d & %s); r = (%s)(d << 1); if (c) r |= 1;' % (top, tp)
        elif h == 'RR':
            b += 'int c = FLAGC; SETF(FC, d & 1); r = (%s)(d >> 1); if (c) r |= %s;' % (tp, top)
        elif h == 'SLA':
            b += 'SETF(FC, d & %s); r = (%s)((%s)d << 1);' % (top, tp, 'int8_t' if sz == 0 else 'int16_t')
        elif h == 'SRA':
            b += 'SETF(FC, d & 1); r = (%s)((%s)d >> 1);' % (tp, 'int8_t' if sz == 0 else 'int16_t')
        elif h == 'SLL':
            b += 'SETF(FC, d & %s); r = (%s)(d << 1);' % (top, tp)
        else:
            b += 'SETF(FC, d & 1); r = (%s)(d >> 1);' % tp
        b += ' %s(ea, r); %s(r);' % (ST[sz], szp)
        if h not in ('RL', 'RR'):
            b += ' sr &= ~(FH | FN);'
        return with_ea(ins, b), None
    for op in ('ADD', 'ADC', 'SUB', 'SBC', 'AND', 'XOR', 'OR', 'CP'):
        if h == op + 'Rm':
            r = reg(sz, R)
            e = alu_expr(op, sz, r, '%s(ea)' % LD[sz])
            return with_ea(ins, ('%s;' % e) if op == 'CP' else '%s = %s;' % (r, e)), None
        if h == op + 'mR':
            r = reg(sz, R)
            e = alu_expr(op, sz, '%s(ea)' % LD[sz], r)
            return with_ea(ins, ('%s;' % e) if op == 'CP' else '%s(ea, %s);' % (ST[sz], e)), None
    return None, None


def body_dst(ins):
    h = ins.handler[7:]
    R = ins.R
    if h == 'LDBi':
        return with_ea(ins, 'storeB(ea, 0x%X);' % ins.imm)
    if h == 'LDWi':
        return with_ea(ins, 'storeW(ea, 0x%X);' % ins.imm)
    if h == 'POPB':
        return with_ea(ins, 'storeB(ea, pop8());')
    if h == 'POPW':
        return with_ea(ins, 'storeW(ea, pop16());')
    if h == 'LDBm16':
        return with_ea(ins, 'storeB(ea, loadB(0x%X));' % ins.imm)
    if h == 'LDWm16':
        return with_ea(ins, 'storeW(ea, loadW(0x%X));' % ins.imm)
    if h == 'LDAW':
        return with_ea(ins, '%s = (uint16_t)ea;' % reg(1, R))
    if h == 'LDAL':
        return with_ea(ins, '%s = ea;' % reg(2, R))
    if h in ('ANDCFA', 'ORCFA', 'XORCFA'):
        c = {'ANDCFA': '&', 'ORCFA': '|', 'XORCFA': '^'}[h]
        return with_ea(ins, 'uint8_t bit = RB(1) & 0xF, mb = (loadB(ea) >> bit) & 1; if (bit < 8) SETF(FC, mb %s FLAGC);' % c)
    if h == 'LDCFA':
        return with_ea(ins, 'uint8_t bit = RB(1) & 0xF; uint8_t mask = (uint8_t)(1 << bit); if (bit < 8) SETF(FC, loadB(ea) & mask);')
    if h == 'STCFA':
        return with_ea(ins, 'uint8_t bit = RB(1) & 0xF; uint8_t cm = (uint8_t)~(1 << bit), set = (uint8_t)(FLAGC << bit); '
                            'if (bit < 8) storeB(ea, (uint8_t)((loadB(ea) & cm) | set));')
    if h == 'LDBR':
        return with_ea(ins, 'storeB(ea, %s);' % reg(0, R))
    if h == 'LDWR':
        return with_ea(ins, 'storeW(ea, %s);' % reg(1, R))
    if h == 'LDLR':
        return with_ea(ins, 'storeL(ea, %s);' % reg(2, R))
    if h in ('ANDCF', 'ORCF', 'XORCF'):
        c = {'ANDCF': '&', 'ORCF': '|', 'XORCF': '^'}[h]
        return with_ea(ins, 'uint8_t mb = (loadB(ea) >> %d) & 1; SETF(FC, mb %s FLAGC);' % (R, c))
    if h == 'LDCF':
        return with_ea(ins, 'SETF(FC, loadB(ea) & 0x%X);' % (1 << R))
    if h == 'STCF':
        return with_ea(ins, 'storeB(ea, (uint8_t)((loadB(ea) & 0x%02X) | (FLAGC << %d)));' % (~(1 << R) & 0xFF, R))
    if h == 'TSET':
        return with_ea(ins, 'SETF(FZ, !(loadB(ea) & 0x%X)); storeB(ea, loadB(ea) | 0x%X); sr |= FH; sr &= ~FN;' % (1 << R, 1 << R))
    if h == 'RES':
        return with_ea(ins, 'storeB(ea, loadB(ea) & 0x%02X);' % (~(1 << R) & 0xFF))
    if h == 'SET':
        return with_ea(ins, 'storeB(ea, loadB(ea) | 0x%X);' % (1 << R))
    if h == 'CHG':
        return with_ea(ins, 'storeB(ea, loadB(ea) ^ 0x%X);' % (1 << R))
    if h == 'BIT':
        return with_ea(ins, 'SETF(FZ, !(loadB(ea) & 0x%X)); sr |= FH; sr &= ~FN;' % (1 << R))
    return None


def body_reg(ins):
    """semantics of a register (reg group) instruction: (C body, dynamic states expr or None)"""
    h = ins.handler[3:]
    sz = ins.size
    c = ins.rcode
    R = ins.R
    X = rc(sz, c) if sz is not None else None
    imm = ins.imm
    if h == 'LDi':
        return '%s = 0x%X;' % (X, imm), None
    if h == 'PUSH':
        return 'push%s(%s);' % (SX[sz], X), None
    if h == 'POP':
        return '%s = pop%s();' % (X, SX[sz]), None
    if h == 'CPL':
        return '%s = (%s)~%s; sr |= FH | FN;' % (X, T[sz], X), None
    if h == 'NEG':
        return '%s = t9_sub%s(0, %s);' % (X, SX[sz], X), None
    if h in ('MULi', 'MULSi', 'DIVi', 'DIVSi', 'MUL', 'MULS', 'DIV', 'DIVS'):
        t = rr_target(ins) if h.endswith('i') else RR_target(ins)
        src = ('0x%X' % imm) if h.endswith('i') else X
        hh = h.rstrip('i')
        if sz == 0:
            tg = rc(1, t)
            b = {'MUL': '%s = (uint16_t)((%s & 0xFF) * (uint8_t)%s);' % (tg, tg, src),
                 'MULS': '%s = (uint16_t)((int8_t)(%s & 0xFF) * (int8_t)%s);' % (tg, tg, src),
                 'DIV': '%s = t9_div8(%s, (uint8_t)%s);' % (tg, tg, src),
                 'DIVS': '%s = t9_divs8((int16_t)%s, (int8_t)%s);' % (tg, tg, src)}[hh]
        else:
            tg = rc(2, t)
            b = {'MUL': '%s = (uint32_t)((%s & 0xFFFF) * (uint16_t)%s);' % (tg, tg, src),
                 'MULS': '%s = (uint32_t)((int16_t)(%s & 0xFFFF) * (int16_t)%s);' % (tg, tg, src),
                 'DIV': '%s = t9_div16(%s, (uint16_t)%s);' % (tg, tg, src),
                 'DIVS': '%s = t9_divs16((int32_t)%s, (int16_t)%s);' % (tg, tg, src)}[hh]
        return b, None
    if h == 'LINK':
        d = imm - 0x10000 if imm >= 0x8000 else imm
        L = rc(2, c)
        return 'push32(%s); %s = T9_XSP; T9_XSP += %d;' % (L, L, d), None
    if h == 'UNLK':
        L = rc(2, c)
        return 'T9_XSP = %s; %s = pop32();' % (L, L), None
    if h == 'DAA':
        return ('{ uint8_t src = %s, res, added = 0, half; uint16_t rc; int setC = 0; uint8_t up = src & 0xF0, lo = src & 0x0F; '
                'if (FLAGC) { if (FLAGH) { setC = 1; added = 0x66; } else { added = lo < 0x0a ? 0x60 : 0x66; setC = 1; } } '
                'else { if (FLAGH) { added = src < 0x9A ? 0x06 : 0x66; } else { if (up < 0x90 && lo > 0x9) added = 0x06; '
                'else if (up > 0x80 && lo > 0x9) added = 0x66; else if (up > 0x90 && lo < 0xa) added = 0x60; } } '
                'if (FLAGN) { rc = (uint16_t)(src - added); half = (uint8_t)((src & 0xF) - (added & 0xF)); } '
                'else { rc = (uint16_t)(src + added); half = (uint8_t)((src & 0xF) + (added & 0xF)); } '
                'res = (uint8_t)rc; SETF(FS, res & 0x80); SETF(FZ, res == 0); SETF(FH, half > 0xF); '
                'if (FLAGN) SETF(FC, res > src || setC); else SETF(FC, res < src || setC); '
                'SETF(FV, t9_parity8(res)); %s = res; }') % (X, X), None
    if h == 'EXTZ':
        return ('%s &= 0xFF;' if sz == 1 else '%s &= 0xFFFF;') % X, None
    if h == 'EXTS':
        if sz == 1:
            return 'if (%s & 0x80) %s |= 0xFF00; else %s &= 0x00FF;' % (X, X, X), None
        return 'if (%s & 0x8000) %s |= 0xFFFF0000u; else %s &= 0x0000FFFF;' % (X, X, X), None
    if h == 'PAA':
        return 'if (%s & 1) %s++;' % (X, X), None
    if h == 'MIRR':
        return '{ uint16_t s = %s, d = 0; for (int b = 0; b < 16; b++) if (s & (1 << b)) d |= (uint16_t)(1 << (15 - b)); %s = d; }' % (X, X), None
    if h == 'MULA':
        L = rc(2, c)
        return ('{ uint32_t s = (uint32_t)((int16_t)loadW(RL0(2)) * (int16_t)loadW(RL0(3))); uint32_t d = %s; '
                'uint32_t r = d + s; SETF(FS, r & 0x80000000u); SETF(FZ, r == 0); '
                'SETF(FV, ((int32_t)d >= 0 && (int32_t)s >= 0 && (int32_t)r < 0) || ((int32_t)d < 0 && (int32_t)s < 0 && (int32_t)r >= 0)); }') % L, None
    if h in ('ANDCFi', 'ORCFi', 'XORCFi', 'ANDCFA', 'ORCFA', 'XORCFA'):
        op = {'AND': '&', 'OR': '|', 'XOR': '^'}[h[:-3]]
        bit = '(uint8_t)(0x%X)' % (imm & 0xF) if h.endswith('i') else '(uint8_t)(RB(1) & 0xF)'
        if sz == 0:
            return '{ uint8_t bit = %s, d = (%s >> bit) & 1; if (bit < 8) SETF(FC, FLAGC %s d); }' % (bit, X, op), None
        return '{ uint8_t bit = %s, d = (%s >> bit) & 1; SETF(FC, FLAGC %s d); }' % (bit, X, op), None
    if h in ('LDCFi', 'LDCFA'):
        bit = '(uint8_t)(0x%X)' % (imm & 0xF) if h.endswith('i') else '(uint8_t)(RB(1) & 0xF)'
        if sz == 0:
            return '{ uint8_t bit = %s; if (bit < 8) SETF(FC, %s & (uint8_t)(1 << bit)); }' % (bit, X), None
        return '{ uint8_t bit = %s; SETF(FC, %s & (uint16_t)(1 << bit)); }' % (bit, X), None
    if h in ('STCFi', 'STCFA'):
        bit = '(uint8_t)(0x%X)' % (imm & 0xF) if h.endswith('i') else '(uint8_t)(RB(1) & 0xF)'
        if sz == 0:
            return ('{ uint8_t bit = %s; uint8_t cm = (uint8_t)~(1 << bit), set = (uint8_t)(FLAGC << bit); '
                    'if (bit < 8) %s = (uint8_t)((%s & cm) | set); }') % (bit, X, X), None
        return ('{ uint8_t bit = %s; uint16_t cm = (uint16_t)~(1 << bit), set = (uint16_t)(FLAGC << bit); '
                '%s = (uint16_t)((%s & cm) | set); }') % (bit, X, X), None
    if h == 'LDCcrr':
        return 'dmaStore%s(0x%X, %s);' % ('BWL'[sz], imm, X), None
    if h == 'LDCrcr':
        return '%s = dmaLoad%s(0x%X);' % (X, 'BWL'[sz], imm), None
    if h in ('RES', 'SET', 'CHG', 'BIT', 'TSET'):
        b = imm & 0xF
        if h == 'RES':
            return '%s &= (%s)~(%s)(1 << %d);' % (X, T[sz], T[sz], b), None
        if h == 'SET':
            return '%s |= (%s)(1 << %d);' % (X, T[sz], b), None
        if h == 'CHG':
            return '%s ^= (%s)(1 << %d);' % (X, T[sz], b), None
        if h == 'BIT':
            return 'SETF(FZ, !(%s & (1 << %d))); sr |= FH; sr &= ~FN;' % (X, b), None
        return 'SETF(FZ, !(%s & (1 << %d))); %s |= (%s)(1 << %d); sr |= FH; sr &= ~FN;' % (X, b, X, T[sz], b), None
    if h[:4] in ('MINC', 'MDEC'):
        k = int(h[4])
        num = (imm + k) & 0xFFFF
        if num == 0:
            return '{ }', None
        if h.startswith('MINC'):
            return 'if ((uint16_t)(%s %% %d) == %d) %s -= %d; else %s += %d;' % (X, num, num - k, X, num - k, X, k), None
        return 'if ((uint16_t)(%s %% %d) == 0) %s += %d; else %s -= %d;' % (X, num, X, num - k, X, k), None
    if h in ('INC', 'DEC'):
        v = R or 8
        if sz == 0:
            return '%s = t9_%s8(%s, %d);' % (X, h.lower(), X, v), None
        return '%s %s %d;' % (X, '+=' if h == 'INC' else '-=', v), None
    if h == 'SCC':
        return '%s = t9_cc(%d) ? 1 : 0;' % (X, ins.cc), None
    if h in ('ADD', 'ADC', 'SUB', 'SBC', 'AND', 'XOR', 'OR', 'CP'):
        r = reg(sz, R)
        e = alu_expr(h, sz, r, X)
        return ('%s;' % e) if h == 'CP' else '%s = %s;' % (r, e), None
    if h == 'LDRr':
        return '%s = %s;' % (reg(sz, R), X), None
    if h == 'LDrR':
        return '%s = %s;' % (X, reg(sz, R)), None
    if h == 'LDr3':
        return '%s = %d;' % (X, R), None
    if h == 'EX':
        r = reg(sz, R)
        return '{ %s t = %s; %s = %s; %s = t; }' % (T[sz], r, r, X, X), None
    if h in ('ADDi', 'ADCi', 'SUBi', 'SBCi', 'ANDi', 'XORi', 'ORi', 'CPi'):
        op = h[:-1]
        e = alu_expr(op, sz, X, '0x%X' % imm)
        return ('%s;' % e) if op == 'CP' else '%s = %s;' % (X, e), None
    if h == 'CPr3':
        return 't9_sub%s(%s, %d);' % (SX[sz], X, R), None
    sh = {'RLC': 'rlc', 'RRC': 'rrc', 'RL': 'rl', 'RR': 'rr', 'SLA': 'sla', 'SRA': 'sra', 'SLL': 'sll', 'SRL': 'srl'}
    if h[:-1] in sh and h[-1] in 'iA':
        name = sh[h[:-1]]
        ptr = '&%s' % X if not X.startswith('RC') else '(%s *)&%s' % (T[sz], X)
        if h[-1] == 'i':
            sa = imm & 0xF or 16
            return 't9_%s%s(%s, %d);' % (name, SX[sz], ptr, sa), None
        base = 6 if sz < 2 else 8
        if name in ('rlc', 'rrc', 'rl', 'rr'):
            stx = '%d + 2 * sa' % base
        else:
            stx = '%d + 2 + 2 * (sa - 1)' % base
        return '{ int sa = RB(1) & 0xF; if (sa == 0) sa = 16; t9_%s%s(%s, sa); st = %s; }' % (name, SX[sz], ptr, stx), 'st'
    return None, None


def translate(ins, ctx):
    """C for one instruction (control flow resolved with ctx: labels of the function, function entries)."""
    h = ins.handler
    nx = ins.next
    x = ins.xstates
    NX = '0x%06X' % nx

    def goto(tgt):
        if tgt in ctx['labels']:
            return 'goto L_%06X;' % tgt
        return 'T9_TAILJ();'

    def end(st, e='%s' % NX):
        return 'T9_END(%s, %s);' % (st, e)

    if not ins.valid or h in ('regBS1F', 'regBS1B', 'iBIOSHLE', 'e', 'es', 'ed', 'er'):
        return None
    pre = 'pc = %s; ' % NX
    g = ins.group
    if g == 'sng':
        n = h[3:]
        simple = {
            'NOP': '', 'NORMAL': '', 'MAX': '', 'HALT': '',
            'PUSHSR': 'push16(sr);', 'POPSR': 'sr = pop16(); changedSP();',
            'EI': 'setStatusIFF(0x%X); int_check_pending();' % (ins.imm or 0),
            'LD8_8': 'storeB(0x%X, 0x%X);' % (ins.imm or 0, ins.imm2 or 0), 'PUSH8': 'push8(0x%X);' % (ins.imm or 0),
            'LD8_16': 'storeW(0x%X, 0x%X);' % (ins.imm or 0, ins.imm2 or 0), 'PUSH16': 'push16(0x%X);' % (ins.imm or 0),
            'INCF': 'setStatusRFP((uint8_t)(((sr & 0x300) >> 8) + 1));', 'DECF': 'setStatusRFP((uint8_t)(((sr & 0x300) >> 8) - 1));',
            'RCF': 'sr &= ~(FN | FV | FC);', 'SCF': 'sr &= ~(FH | FN); sr |= FC;', 'CCF': 'sr &= ~FN; SETF(FC, !FLAGC);',
            'ZCF': 'sr &= ~FN; SETF(FC, !FLAGZ);', 'PUSHA': 'push8(RB(1));', 'POPA': 'RB(1) = pop8();',
            'EX': '{ uint8_t f = sr & 0xFF; sr = (sr & 0xFF00) | f_dash; f_dash = f; }',
            'LDF': 'setStatusRFP(0x%X);' % (ins.imm or 0), 'PUSHF': 'push8(sr & 0xFF);',
            'POPF': 'sr = (sr & 0xFF00) | pop8();',
            'LDB': '%s = 0x%X;' % (reg(0, ins.first & 7), ins.imm or 0),
            'PUSHW': 'push16(%s);' % reg(1, ins.first & 7), 'LDW': '%s = 0x%X;' % (reg(1, ins.first & 7), ins.imm or 0),
            'PUSHL': 'push32(%s);' % reg(2, ins.first & 7), 'LDL': '%s = 0x%X;' % (reg(2, ins.first & 7), ins.imm or 0),
            'POPW': '%s = pop16();' % reg(1, ins.first & 7), 'POPL': '%s = pop32();' % reg(2, ins.first & 7),
            'LDX': 'storeB(0x%X, 0x%X);' % (ins.imm or 0, ins.imm2 or 0),
        }
        if n in simple:
            return pre + simple[n] + ' ' + end(ins.states)
        if n in ('JP16', 'JP24'):
            return 'pc = 0x%06X; %s %s' % (ins.target, end(7, '0x%06X' % ins.target), goto(ins.target))
        if n in ('CALL16', 'CALL24', 'CALR'):
            return '%spush32(%s); pc = 0x%06X; %s T9_CALL(%s);' % (pre, NX, ins.target, end(12, '0x%06X' % ins.target), NX)
        if n in ('JR', 'JRL'):
            if ins.cc == 8:
                return 'pc = 0x%06X; %s %s' % (ins.target, end(8, '0x%06X' % ins.target), goto(ins.target))
            if ins.cc == 0:
                return pre + end(4)
            return 'if (t9_cc(%d)) { pc = 0x%06X; %s %s } %s%s' % (
                ins.cc, ins.target, end(8, '0x%06X' % ins.target), goto(ins.target), pre, end(4))
        if n == 'RET':
            return '{ uint32_t r = pop32(); pc = r; %s return T9_RET; }' % end(9, 'r')
        if n == 'RETD':
            d = ins.imm
            return '{ uint32_t r = pop32(); pc = r; T9_XSP += %d; %s return T9_RET; }' % (d, end(9, 'r'))
        if n == 'RETI':
            return '{ uint16_t t = pop16(); uint32_t r = pop32(); pc = r; sr = t; changedSP(); %s return T9_RET; }' % end(12, 'r')
        if n == 'SWI':
            k = ins.imm
            if k == 1:
                return ('%spush32(%s); { uint32_t t = loadL(0xFFFE00 + ((RCB(0x31) & 0x1F) << 2)); pc = t; %s } T9_CALL(%s);'
                        % (pre, NX, end(16, 't'), NX))
            if 3 <= k <= 6:
                return '%sset_interrupt(%d, true); %s' % (pre, k - 3, end(16))
            return pre + end(16)
        return None
    if g == 'src':
        b, dyn = body_src(ins)
        if b is None:
            return None
        if dyn:
            return '%s{ int st; %s %s }' % (pre, b, end('(uint8_t)(st + %d)' % x if x else '(uint8_t)st'))
        return pre + b + ' ' + end(ins.states)
    if g == 'dst':
        n = h[7:]
        if n in ('JP', 'CALL', 'RET'):
            cc = ins.cc
            if n == 'RET':
                if cc == 0:
                    return pre + end(6 + x)
                ret = '{ uint32_t r = pop32(); pc = r; %s return T9_RET; }' % end(12 + x, 'r')
                if cc == 8:
                    return ret
                return 'if (t9_cc(%d)) %s %s%s' % (cc, ret, pre, end(6 + x))
            if ins.ea[0] == 'abs':
                tgt = '0x%06X' % ins.target
                if n == 'JP':
                    take = 'pc = %s; %s %s' % (tgt, end(9 + x, tgt), goto(ins.target))
                else:
                    take = 'push32(%s); pc = %s; %s T9_CALL(%s);' % (NX, tgt, end(12 + x, tgt), NX)
                if cc == 8:
                    return (pre + take) if n == 'CALL' else take
                if cc == 0:
                    return pre + end(6 + x)
                return '%sif (t9_cc(%d)) { %s } else { %s }' % (pre, cc, take, end(6 + x))
            # computed target
            if n == 'JP':
                take = with_ea(ins, 'pc = ea; %s' % end(9 + x, 'ea')) + ' T9_TAILJ();'
            else:
                take = with_ea(ins, 'push32(%s); pc = ea; %s' % (NX, end(12 + x, 'ea'))) + ' T9_CALL(%s);' % NX
            if cc == 8:
                return pre + take
            if cc == 0:
                # the mode's side effects (pre-decrement / post-increment) happen even when not taken
                return pre + with_ea(ins, '(void)ea;') + ' ' + end(6 + x)
            return '%sif (t9_cc(%d)) { %s } else { %s %s }' % (pre, cc, take, with_ea(ins, '(void)ea;'), end(6 + x))
        b = body_dst(ins)
        if b is None:
            return None
        return pre + b + ' ' + end(ins.states)
    if g == 'reg':
        if h == 'regDJNZ':
            X = rc(ins.size, ins.rcode)
            return ('%s--; if (%s != 0) { pc = 0x%06X; %s %s } %s%s' % (
                X, X, ins.target, end(11 + x, '0x%06X' % ins.target), goto(ins.target), pre, end(7 + x)))
        b, dyn = body_reg(ins)
        if b is None:
            return None
        if dyn:
            return '%s{ int st; %s %s }' % (pre, b, end('(uint8_t)(st + %d)' % x if x else '(uint8_t)st'))
        return pre + b + ' ' + end(ins.states)
    return None


# ---------------------------------------------------------------- analysis

def explore(mem, entry, entries):
    """instructions of the function at `entry`: reachable by fall-through and jumps, not into other entries"""
    seen = {}
    work = [entry]
    while work:
        a = work.pop()
        if a in seen:
            continue
        ins = mem.decode(a)
        if ins is None:
            continue
        seen[a] = ins
        f = ins.flow
        succ = []
        if not ins.valid:
            continue
        if f in ('seq', 'call', 'ccall', 'icall', 'cicall', 'swi'):
            succ.append(ins.next)
        if f in ('cjump', 'djnz', 'cret', 'cijump'):
            succ.append(ins.next)
        if f in ('jump', 'cjump', 'djnz') and ins.target is not None:
            if ins.target not in entries or ins.target == entry:
                succ.append(ins.target)
        for s in succ:
            if s not in seen and (s not in entries or s == entry):
                work.append(s)
    return seen


def calls_of(ins):
    if ins.flow in ('call', 'ccall') and ins.target is not None:
        return [ins.target]
    return []


def analyze(mem, seeds, max_funcs=100000):
    entries = set(seeds)
    funcs = {}
    changed = True
    while changed:
        changed = False
        for e in sorted(entries):
            if e in funcs:
                continue
            body = explore(mem, e, entries)
            funcs[e] = body
            for ins in body.values():
                for t in calls_of(ins):
                    if t not in entries and mem.decode(t) is not None:
                        entries.add(t); changed = True
        # a new entry splits functions explored before it: redo those that reach it
        if changed:
            for e in list(funcs):
                if any(a in entries and a != e for a in funcs[e]):
                    del funcs[e]
    return funcs


# ---------------------------------------------------------------- emission

HOOKS = {}   # address -> C replacing the instruction's effect (recomp.json "hooks"; BCW: the BC register)

FALL = ('seq', 'call', 'ccall', 'icall', 'cicall', 'swi', 'cjump', 'djnz', 'cret', 'cijump')


def emit_function(e, body, stats, name=None):
    """the C function of entry `e`: instructions in address order, gotos where that order is not the flow"""
    addrs = sorted(body)
    labels = {e}
    for ins in body.values():
        if ins.flow in ('jump', 'cjump', 'djnz') and ins.target in body:
            labels.add(ins.target)
    for i, a in enumerate(addrs):
        ins = body[a]
        if ins.valid and ins.flow in FALL and ins.next in body:
            if i + 1 >= len(addrs) or addrs[i + 1] != ins.next:
                labels.add(ins.next)
    ctx = {'labels': labels}
    lines = ['int %s(void)' % (name or 'f_%06X' % e), '{']
    if addrs[0] != e:
        lines.append('    goto L_%06X;' % e)
    for i, a in enumerate(addrs):
        ins = body[a]
        lab = 'L_%06X: ' % a if a in labels else ''
        c = translate(ins, ctx)
        lines.append('    /* %06X %s */' % (a, mnemonic(ins).replace('*/', '* /')))
        if c is None:
            stats['interp'] += 1
            if ins.valid and ins.flow == 'seq' and ins.handler in ('regBS1F', 'regBS1B'):
                lines.append('    %st9_interp_one(0x%06X);' % (lab, a))
            else:
                lines.append('    %spc = 0x%06X; return T9_TAIL;   /* left to the core */' % (lab, a))
                continue
        else:
            stats['converted'] += 1
            CONVERTED.add((a, ins.length))
            if a in HOOKS:                       # recomp.json "hooks": the instruction's effect replaced (pc, cycles kept)
                m = re.match(r'(pc = 0x[0-9A-F]+; )(.*)( T9_END\(.*\);)$', c, re.S)
                if not m: sys.exit('hook at %06X: no pc / T9_END around "%s"' % (a, c))
                c = m.group(1) + HOOKS[a].replace('BCW', '((uint16_t *)&gprBank[statusRFP][1])[0]') + m.group(3)
                stats['hooked'] += 1
            if re.search(r'RL1\(7\) = (?!\(RL1\(7\))', c):
                # a load of XSP (LD XSP,...: a task switch back to the scheduler's stack): when it raises the
                # stack, the C frames between are of the context the game left - this one ends, its dispatcher
                # goes on at pc (T9_TAIL) instead of nesting a frame per switch
                c = 't9_o7 = RL1(7); ' + c + ' if ((int32_t)(RL1(7) - t9_o7) > 0) return T9_TAIL;'
                stats['sp_loads'] = stats.get('sp_loads', 0) + 1
            lines.append('    %sT9_I(); %s' % (lab, c))
        if ins.flow in FALL:
            if ins.next not in body:
                lines.append('    pc = 0x%06X; return T9_TAIL;' % ins.next)
            elif i + 1 >= len(addrs) or addrs[i + 1] != ins.next:
                lines.append('    goto L_%06X;' % ins.next)
    lines.append('}')
    return lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rom')
    ap.add_argument('-o', '--out', required=True)
    ap.add_argument('-c', '--config', required=True)
    ap.add_argument('--list', help='write the converted instructions (address length) here')
    a = ap.parse_args()
    rom = open(a.rom, 'rb').read()
    cfg = json.load(open(a.config))
    mem = Memory(rom)
    # code the game copies from the cartridge to RAM and runs there (SHP's flash routines at $6E00: the flash
    # can't be read while it is written): each copy compiled at its RAM address from its cartridge bytes, in a pass of
    # its own (several copies share an address); the runtime takes a copy's C only while RAM holds its bytes
    ram_code = [(int(c['ram'], 16), int(c['rom'], 16), int(c['len'], 16)) for c in cfg.get('ram_code', [])
                if isinstance(c, dict)]
    HOOKS.update({int(k, 16): v for k, v in cfg.get('hooks', {}).items() if not k.startswith('_')})
    seeds = set(int(k, 16) for k in cfg.get('seeds', {}))
    start = int.from_bytes(rom[0x1C:0x20], 'little') & 0xFFFFFF
    seeds.add(start)
    seeds = {s for s in seeds if mem.decode(s) is not None}
    funcs = analyze(mem, seeds)
    ram_funcs = []                                # (copy index, entry, body)
    for ci, (ra, src, n) in enumerate(ram_code):
        img = bytearray(0x4000); img[ra - 0x4000:ra - 0x4000 + n] = rom[src - 0x200000:src - 0x200000 + n]
        cm = Memory(rom, bytes(img))
        cm.decode = (lambda d, lo, hi: lambda x: d(x) if lo <= x < hi else None)(cm.decode, ra, ra + n)
        ram_funcs += [(ci, e, b) for e, b in sorted(analyze(cm, {ra}).items())]
    os.makedirs(a.out, exist_ok=True)
    for f in os.listdir(a.out):
        if f.startswith('recomp_') and f.endswith('.c'):
            os.remove(os.path.join(a.out, f))
    stats = defaultdict(int)
    per_file = 300
    keys = sorted(funcs)
    for fi in range(0, len(keys), per_file):
        chunk = keys[fi:fi + per_file]
        out = ['/* generated by t9_generate.py from the cartridge - do not commit */',
               '#include <ngpc/t9.h>', '']
        for e in chunk:
            out.append('int f_%06X(void);' % e)
        out.append('')
        for e in chunk:
            out.extend(emit_function(e, funcs[e], stats))
            out.append('')
        open(os.path.join(a.out, 'recomp_%03d.c' % (fi // per_file)), 'w').write('\n'.join(out))
    if ram_funcs:
        out = ['/* generated by t9_generate.py from the cartridge - do not commit: code the game copies to RAM */',
               '#include <ngpc/t9.h>', '']
        for ci, e, b in ram_funcs:
            out.extend(emit_function(e, b, stats, 'f_R%d_%06X' % (ci, e)))
            out.append('')
        open(os.path.join(a.out, 'recomp_ram.c'), 'w').write('\n'.join(out))
    tab = ['/* generated - function table */', '#include <ngpc/t9.h>', '#include <stddef.h>']
    for e in keys:
        tab.append('int f_%06X(void);' % e)
    tab.append('const struct t9_func_entry t9_funcs[] = {')
    for e in keys:
        tab.append('    { 0x%06X, f_%06X },' % (e, e))
    tab.append('};')
    tab.append('const size_t t9_nfuncs = %d;' % len(keys))
    for ci, e, _ in ram_funcs:
        tab.append('int f_R%d_%06X(void);' % (ci, e))
    tab.append('/* code copied to RAM: (RAM address, length, the cartridge bytes it was compiled from), its functions */')
    tab.append('const struct t9_ram_code t9_ram_codes[] = {')
    for ra, src, n in ram_code:
        tab.append('    { 0x%04X, %d, (const uint8_t[]){ %s } },' % (ra, n, ', '.join('0x%02X' % x for x in rom[src - 0x200000:src - 0x200000 + n])))
    tab.append('    { 0, 0, NULL }')
    tab.append('};')
    tab.append('const struct t9_ram_func t9_ram_funcs[] = {')
    for ci, e, _ in ram_funcs:
        tab.append('    { 0x%04X, %d, f_R%d_%06X },' % (e, ci, ci, e))
    tab.append('    { 0, 0, NULL }')
    tab.append('};')
    open(os.path.join(a.out, 'recomp_table.c'), 'w').write('\n'.join(tab) + '\n')
    if a.list:
        with open(a.list, 'w') as f:
            for ad, ln in sorted(CONVERTED):
                f.write('%06X %d\n' % (ad, ln))
    print('t9_generate: %d functions, %d instruction statements (%d distinct instructions), %d left to the core'
          % (len(funcs), stats['converted'], len(CONVERTED), stats['interp']))


if __name__ == '__main__':
    main()
