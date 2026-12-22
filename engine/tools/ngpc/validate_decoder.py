#!/usr/bin/env python3
"""Check the TLCS-900/H decoder against the reference core's executed-code map (ngp_ref NGP_PCS=file).

For every instruction address the core executed in the cartridge: the decoder's length equals the bytes the
core fetched (instructions that fall through), and its state count equals the core's (every count the core
recorded there is one the decoder predicts: both of a conditional branch's). Prints the mismatches and totals.

    python3 validate_decoder.py rom.ngc pcs.txt [ram.bin]
"""
import sys
import os
from collections import Counter
sys.path.insert(0, os.path.dirname(__file__))
from tlcs900_decode import Memory, mnemonic


def main():
    rom = open(sys.argv[1], 'rb').read()
    ram = open(sys.argv[3], 'rb').read() if len(sys.argv) > 3 else None
    mem = Memory(rom, ram)
    n = bad_len = bad_cyc = invalid = skipped = 0
    regions = Counter()
    handlers = Counter()
    for line in open(sys.argv[2]):
        a, cnt, cmin, cmax, ln = line.split()
        a = int(a, 16); cmin = int(cmin); cmax = int(cmax); ln = int(ln)
        region = 'rom' if a >= 0x200000 and a < 0xFF0000 else 'bios' if a >= 0xFF0000 else 'ram'
        regions[region] += 1
        if region != 'rom' and not (region == 'ram' and ram):
            skipped += 1
            continue
        ins = mem.decode(a)
        n += 1
        handlers[ins.handler] += 1
        if not ins.valid:
            invalid += 1
            print('INVALID', ins, ins.why)
            continue
        if ins.flow in ('seq', 'swi') and ins.handler not in ('sngSWI', 'sngEI') and ln != ins.length:   # EI: an interrupt taken there
            bad_len += 1
            print('LEN %d != %d' % (ins.length, ln), ins)
        st = ins.states
        if st is None:
            continue
        want = set(st) if isinstance(st, tuple) else {st}
        if cmin not in want or cmax not in want:
            bad_cyc += 1
            print('STATES core %d..%d decoder %s' % (cmin, cmax, st), ins)
    print('regions:', dict(regions))
    print('%d cartridge instructions checked: %d length mismatches, %d state mismatches, %d undecodable; %d skipped'
          % (n, bad_len, bad_cyc, invalid, skipped))
    print('handlers used: %d distinct' % len(handlers))
    return 1 if bad_len or bad_cyc or invalid else 0


if __name__ == '__main__':
    sys.exit(main())
