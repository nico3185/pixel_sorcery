#!/usr/bin/env python3
"""Instructions of an executed-code map (ngp_ref NGP_PCS) that address given RAM locations directly (absolute
operands), with their mnemonics: where a variable is read and written.

    python3 xref.py rom.ngc pcs.txt ADDR [ADDR...]     (hex; a range A-B also)
"""
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tlcs900_decode import Memory, mnemonic


def main():
    mem = Memory(open(sys.argv[1], 'rb').read())
    want = set()
    for a in sys.argv[3:]:
        if '-' in a:
            lo, hi = (int(x, 16) for x in a.split('-'))
            want.update(range(lo, hi + 1))
        else:
            want.add(int(a, 16))
    for line in open(sys.argv[2]):
        pc = int(line.split()[0], 16)
        if pc < 0x200000 or pc >= 0xFF0000:
            continue
        ins = mem.decode(pc)
        hit = None
        if ins.ea and ins.ea[0] == 'abs' and any(ins.ea[1] + k in want for k in range(4)):
            hit = ins.ea[1]
        if ins.handler in ('srcLD16m', 'DST_dstLDBm16', 'DST_dstLDWm16') and ins.imm in want:
            hit = ins.imm
        if ins.handler in ('sngLDW', 'sngLDL') and ins.imm in want:
            hit = ins.imm
        if hit is not None:
            print(ins)


if __name__ == '__main__':
    main()
