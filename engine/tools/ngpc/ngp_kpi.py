#!/usr/bin/env python3
"""NGPC coverage: cartridge instructions the reference executed (union of ngp_ref NGP_PCS maps) against the
instructions the generator converted (t9_generate.py --list). Coverage = converted instructions that ran at
least once; also what ran but is not converted (the next seeds' work).

    python3 ngp_kpi.py converted.txt pcs1.txt [pcs2.txt ...]
"""
import sys


def main():
    conv = set()
    for line in open(sys.argv[1]):
        a, n = line.split()
        conv.add(int(a, 16))
    ran = set()
    for p in sys.argv[2:]:
        for line in open(p):
            a = int(line.split()[0], 16)
            if 0x200000 <= a < 0xFF0000:
                ran.add(a)
    both = ran & conv
    print('cartridge instructions executed by the reference: %d' % len(ran))
    print('converted by the generator: %d' % len(conv))
    print('executed and converted: %d (%.2f%% of executed; %.1f%% of converted ran)' % (
        len(both), 100.0 * len(both) / max(1, len(ran)), 100.0 * len(both) / max(1, len(conv))))
    missing = sorted(ran - conv)
    print('executed, not converted: %d' % len(missing))
    for a in missing[:20]:
        print('  %06X' % a)


if __name__ == '__main__':
    main()
