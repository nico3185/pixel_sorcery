#!/usr/bin/env python3
"""The states of a Neo Geo Pocket title's objects, from the cartridge alone: entries the recompiler needs though no play reached them.

An object of SHP is a task whose first long is the routine to run at its next step; a routine names the next one by
LD XWA,address / LD (XIZ),XWA, or starts another object by LD XWA,address / CALL $237752. A state never named to the recompiler (recomp.json's
"seeds") is run by the interpreter: a boss at a third of its speed. Two classes:

    reached   named by an instruction of a routine that is itself reached: followed from the title's seeds through jumps, calls and states,
              again until nothing new comes
    scanned   the same bytes elsewhere in the cartridge: a routine nothing known leads to (an object placed by a level's table, say), or data

Both only if the code there is sound: every path decodes, stays in the cartridge, and one ends (a return, a jump). "xiz": it uses its object.
Candidates, not proof that the game ever goes there. On SHP: of 281 known states taken out of the seeds 280 come back as reached, 1
as scanned; the soundness test refuses 83% of random addresses of the cartridge, 90% in the levels' maps, and none of the 628 candidates.

    python3 ngp_states.py rom.ngc recomp.json [-o list.txt]        the states that are not seeds: address class instructions xiz named-at
"""
import argparse
import json
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tlcs900_decode import Memory, load_rom

SPAWN = 0x237752
ENDS = ('ret', 'reti', 'ijump')
JUMPS = ('jump', 'cjump', 'djnz')
CALLS = ('call', 'ccall')
LIMIT = 4000                                    # instructions: more is no routine


def in_cart(a):
    return 0x200000 <= a < 0x400000


def explore(mem, entry):
    """The routine at entry: its instructions by address, whether it is sound (see above)."""
    body, work, ends = {}, [entry], False
    while work:
        a = work.pop()
        while a not in body:
            i = mem.decode(a) if in_cart(a) else None
            if i is None or not i.valid or len(body) > LIMIT:
                return body, False
            body[a] = i
            if i.flow in JUMPS and i.target is not None:
                if not in_cart(i.target):
                    return body, False
                work.append(i.target)
            if i.flow in CALLS and i.target is not None and not in_cart(i.target):
                return body, False
            if i.flow in ENDS or i.flow == 'jump':
                ends = True
                break
            a = i.next
    return body, ends


def named(body):
    """The states its instructions name -> where."""
    out = {}
    for a, i in body.items():
        if i.raw[0] != 0x40 or i.length != 5:                   # LD XWA,imm32
            continue
        n = body.get(i.next)
        if n is not None and (bytes(n.raw[:2]) == b'\xb6\x60' or (n.flow == 'call' and n.target == SPAWN)) and in_cart(i.imm):
            out[i.imm] = a
    return out


def reach(mem, seeds):
    """-> every entry reached from the seeds, the states among them -> where they are named."""
    seen, states, work = set(), {}, list(seeds)
    while work:
        e = work.pop()
        if e in seen or not in_cart(e):
            continue
        seen.add(e)
        body, ok = explore(mem, e)
        if not ok:
            continue
        for s, at in named(body).items():
            states.setdefault(s, at)
            work.append(s)
        work += [i.target for i in body.values() if i.flow in CALLS and i.target is not None]
    return seen, states


def scan(rom):
    out = {}
    for m in re.finditer(rb'\x40(...)\x00(?:\xb6\x60|\x1d' + SPAWN.to_bytes(3, 'little') + rb')', rom[:0x200000], re.S):
        a = int.from_bytes(m.group(1), 'little')
        if in_cart(a):
            out.setdefault(a, m.start() + 0x200000)
    return out


def states_of(rom, seeds):
    """-> [(address, class, instructions, uses XIZ, named at)], those refused: [(address, class)]"""
    mem = Memory(rom)
    seen, states = reach(mem, seeds)
    rest = {a: at for a, at in scan(rom).items() if a not in states}
    good, bad = [], []
    for cls, d in (('reached', states), ('scanned', rest)):
        for a, at in d.items():
            if a in seeds:
                continue
            body, ok = explore(mem, a)
            if ok:
                good.append((a, cls, len(body), any('XIZ' in str(i) for i in body.values()), at))
            else:
                bad.append((a, cls))
    return sorted(good), sorted(bad)


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('rom')
    p.add_argument('config')
    p.add_argument('-o', '--out')
    a = p.parse_args()
    seeds = {int(k, 16) for k in json.load(open(a.config)).get('seeds', {})}
    good, bad = states_of(load_rom(a.rom), seeds)
    f = open(a.out, 'w') if a.out else sys.stdout
    for s, cls, n, xiz, at in good:
        print('0x%06X %s %d %s 0x%06X' % (s, cls, n, 'xiz' if xiz else '-', at), file=f)
    for cls in ('reached', 'scanned'):
        g = [x for x in good if x[1] == cls]
        print('ngp_states: %s: %d not seeds (%d use their object), %d refused' % (cls, len(g), sum(x[3] for x in g), sum(x[1] == cls for x in bad)), file=sys.stderr)


if __name__ == '__main__':
    main()
