#!/usr/bin/env python3
"""data_from_map.py TITLE [OTHER@OFFSET ...] [--dry]: recomp.json 'data' refreshed from the code maps - the words the
generated C converts that a community disassembly calls data (data decoded as code: a word whose bits a 68000
ignores is re-encoded differently, code2bin's ROM then differs from the player's).

The map: games/T/build/disasm_map.json's code_addrs (disasm_map.py, from a disassembly that reassembles to the ROM).
TITLE's own map when it has one; OTHER@OFFSET: another title's map placed at OFFSET in TITLE's ROM, counted only
where TITLE's ROM holds that title's bytes (256-byte blocks) - a lock-on title with no disassembly of its own
(SHK2: SHK@0 and SH2@200000; SHK1: SH1@0). A converted word in a mapped
block that is not an instruction start in the map goes to 'data': the generator leaves it to rom_rest.bin and the
interpreter (a run that does execute it is still run, by the interpreter). Words outside every mapped block are
left alone, except with --ignored-bits: the words code2bin.py (games/T/build/code2bin.json) found re-encoded with
bits a 68000 ignores set in the ROM - an assembler never sets them, so no source produced those bytes as code (SHK2's
own 256 KB, which no disassembly maps). Regenerate the title after (recomp.sh), then code2bin.py.
"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kpi   # noqa: E402

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ROMS = os.environ.get('PS_ROMS', os.path.join(os.path.dirname(REPO), 'roms'))
BLK = 0x100            # byte comparison granularity: a patch elsewhere does not unmap a whole bank


def rom_of(t):
    return open(os.path.join(ROMS, json.load(open(os.path.join(REPO, 'games', t, 'sidebyside.json')))['rom']), 'rb').read()


def main():
    t = sys.argv[1]
    others = [a for a in sys.argv[2:] if '@' in a]
    dry = '--dry' in sys.argv
    ign = '--ignored-bits' in sys.argv
    g = os.path.join(REPO, 'games', t)
    rom = rom_of(t)
    maps = [(t, 0)] if os.path.exists(os.path.join(g, 'build', 'disasm_map.json')) else []
    maps += [(o.split('@')[0], int(o.split('@')[1], 16)) for o in others]
    code, mapped = set(), set()           # instruction starts; 256-byte blocks a map covers with the same bytes
    for o, off in maps:
        r = rom if o == t else rom_of(o)
        for b in range(0, len(r), BLK):
            if off + b + BLK <= len(rom) and rom[off + b:off + b + BLK] == r[b:b + BLK]:
                mapped.add((off + b) // BLK)
        code |= {int(a, 16) + off for a in json.load(open(os.path.join(REPO, 'games', o, 'build', 'disasm_map.json')))['code_addrs']}
    conv, _ = kpi.generated(g, len(rom))
    new = sorted(a for a in conv if a // BLK in mapped and a not in code)
    if ign:
        cj = os.path.join(g, 'build', 'code2bin.json')
        new = sorted(set(new) | {int(a, 16) for a in json.load(open(cj))['differ_data_like']})
    cp = os.path.join(g, 'recomp.json')
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'recompiler'))
    import recomp_config
    old = set(recomp_config.load(cp).get('data', []))     # recomp_data.json (and any list left in recomp.json)
    add = ['%06X' % a for a in new if '%06X' % a not in old]
    print(f'{t}: maps {", ".join(f"{o}@{off:X}" for o, off in maps) or "none"}{" + code2bin ignored bits" if ign else ""} cover {len(mapped) * BLK // 1024} KB of {len(rom) // 1024} KB; '
          f'{len(conv)} converted, {len(new)} of them data; {len(add)} new to recomp_data.json ({len(old)} there)')
    if add and not dry:
        recomp_config.save_data(cp, old | set(add))


if __name__ == '__main__':
    main()
