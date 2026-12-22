#!/usr/bin/env python3
"""Function entries for the NGPC recompiler from the reference tracer's control-flow log (ngp_ref NGP_FLOW=file),
merged into a title's recomp.json "seeds": call targets (static and computed: CALL, CALR, CALL cc,(mem), SWI 1),
computed-jump targets (JP (mem)), and interrupt handlers (the 'I' transfers). Only cartridge addresses.

    python3 ngp_seeds.py rom.ngc recomp.json flow.txt [flow2.txt ...]
"""
import json
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tlcs900_decode import Memory


def in_cart(a):
    return 0x200000 <= a < 0x400000 or 0x800000 <= a < 0xA00000


def seeds_from_flow(mem, paths):
    out = {}
    for p in paths:
        for line in open(p):
            parts = line.split()
            if len(parts) != 3:
                continue
            fr, to, k = int(parts[0], 16), int(parts[1], 16), parts[2]
            if not in_cart(to):
                continue
            if k == 'I':
                out[to] = 'irq'
                continue
            ins = mem.decode(fr) if in_cart(fr) else None
            if ins is None:
                continue
            if ins.flow in ('call', 'ccall', 'icall', 'cicall', 'swi'):
                out.setdefault(to, 'call')
            elif ins.flow in ('ijump', 'cijump'):
                out.setdefault(to, 'jump')
    return out


def main():
    rom = open(sys.argv[1], 'rb').read()
    cfg_path = sys.argv[2]
    cfg = json.load(open(cfg_path)) if os.path.exists(cfg_path) else {}
    mem = Memory(rom)
    found = seeds_from_flow(mem, sys.argv[3:])
    seeds = cfg.setdefault('seeds', {})
    new = 0
    for a, k in sorted(found.items()):
        key = '0x%06X' % a
        if key not in seeds:
            seeds[key] = '%s_%06X' % ({'irq': 'irq', 'call': 'sub', 'jump': 'loc'}[k], a)
            new += 1
    cfg['seeds'] = dict(sorted(seeds.items()))
    with open(cfg_path, 'w') as f:
        json.dump(cfg, f, indent=2)
        f.write('\n')
    print('ngp_seeds: %d entries found, %d new, %d seeds' % (len(found), new, len(seeds)))


if __name__ == '__main__':
    main()
