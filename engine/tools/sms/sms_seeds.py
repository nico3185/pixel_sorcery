#!/usr/bin/env python3
"""sms_seeds.py --rom ROM --recomp games/T/recomp.json [--flow FLOW]... [--pcs PCS]...: seeds for sms_generate.py
from the reference tracer's logs (sms_ref: SMS_FLOW control transfers, SMS_PCS executed-code map).

Seeds: the ROM targets of every control transfer (jumps, calls, returns, interrupts), and any executed instruction
the static walk from them still misses (code reached through RAM, a bank switch). Merged into recomp.json's
"seeds"; prints how many of the executed ROM instructions the walk now covers."""
import argparse
import json
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sms_generate as G  # noqa: E402


def keys_of(path, col):
    out = set()
    for line in open(path):
        p = line.split()
        if len(p) <= col or p[col].endswith(':R'):
            continue
        out.add(G.parse_key(p[col]))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rom', required=True)
    ap.add_argument('--recomp', required=True)
    ap.add_argument('--flow', action='append', default=[])
    ap.add_argument('--pcs', action='append', default=[])
    a = ap.parse_args()
    rom = open(a.rom, 'rb').read()
    cfg = json.load(open(a.recomp)) if os.path.exists(a.recomp) else {}
    seeds = {G.parse_key(s) for s in cfg.get('seeds', [])} | {(0, 0)}
    n0 = len(seeds)
    for f in a.flow:
        seeds |= keys_of(f, 1)
    ran = set()
    for f in a.pcs:
        ran |= keys_of(f, 0)
    code = G.walk(rom, sorted(seeds))
    miss = ran - set(code)
    # an executed instruction the walk misses: seed the first of each run of them
    for k in sorted(miss):
        if not any((k[0] - d, k[1] - d) in miss for d in range(1, 5)):
            seeds.add(k)
    code = G.walk(rom, sorted(seeds))
    left = ran - set(code)
    cfg['seeds'] = [G.fmt_key(k) for k in sorted(seeds)]
    json.dump(cfg, open(a.recomp, 'w'), indent=1)
    open(a.recomp, 'a').write('\n')
    print(f'sms_seeds: {n0} -> {len(seeds)} seeds; walk {len(code)} instructions; '
          f'executed ROM instructions covered {len(ran) - len(left)}/{len(ran)}')


if __name__ == '__main__':
    main()
