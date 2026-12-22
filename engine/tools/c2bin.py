#!/usr/bin/env python3
"""c2bin.py TITLE [--show N]: the ROM rebuilt from the generated C statements - asm -> C -> bin, the proof that the C
the native port runs says exactly the original's instructions.

code2bin.py rebuilds the ROM from the "asm:" comments beside the C; nothing there checks the C itself (a C statement
adding 2 under a comment "addq #1" would still rebuild the same ROM). Here each instruction's bytes are the ones whose
translation IS that C statement: for every ITRACE statement in games/TITLE/src/recomp/*.c (every copy - an
instruction shared by several functions is converted once per function), the translator (generate.py's, unchanged)
is run on candidate bytes in the statement's own context, read from the C alone (its function's region from the
header comment, the labels the C defines, a jump table's cases from its switch), and its C must equal the file's,
character for character (C comments, which compile to nothing, and the asm comment left out). The candidate comes from the comment (code2bin.assemble): only a
hint - a wrong hint gives a different C and the statement fails. A statement whose C matches no candidate leaves
its bytes out of the image (zeros), so the ROM differs. The rest of the image: rom_rest.bin (the bytes no instruction
was converted from). The player's ROM is read only at the end, for the comparison. Writes games/TITLE/build/c2bin.json.

Not covered (by design): what each C macro does (M68K_ADD16 computing the right flags) - the per-macro test against
the 68000.
"""
import glob
import hashlib
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, 'recompiler'))
import code2bin   # noqa: E402
REPO = code2bin.REPO

ITR = re.compile(r'^\s*(ITRACE\(0x([0-9A-Fa-f]+)\);.*?)\s*/\* asm: (.*?) \*/\s*$')
HDR = re.compile(r'^/\* \$([0-9A-F]+)-\$([0-9A-F]+)  \(')
REG = re.compile(r'^/\* region \$([0-9A-F]+)-\$([0-9A-F]+), entered at')
LBL = re.compile(r'^([A-Za-z_][A-Za-z_0-9]*):\s*$')
FN = re.compile(r'^void ([A-Za-z_][A-Za-z_0-9]*)\(void\) \{')
CASE = re.compile(r'case 0x([0-9A-F]+):')
CHEAT = re.compile(r'^\s*if \(ps_cheat\((\d+)\)\) \{')
ELSE = re.compile(r'^\s*\} else \{\s*$')


def parse(src):
    """[(addr, C statement, asm comment, (region start, end), the function's labels)], labels {addr: name},
    switches {addr: [cases]}"""
    blocks, labels, switches, cheats = [], {}, {}, []
    defined = set()
    names = {}                                     # addr -> every name the C gives it
    for f in sorted(glob.glob(os.path.join(src, '*.c'))):
        hdr = reg = None
        pend = []                                  # label lines waiting for their instruction's address
        cheat = None                               # in a cheat site's patched side: (n, its lines' statements)
        for line in open(f, errors='replace'):
            m = CHEAT.match(line)
            if m: cheat = int(m.group(1)); continue
            if cheat is not None and ELSE.match(line): cheat = None; continue
            m = HDR.match(line)
            if m:
                hdr = (int(m.group(1), 16), int(m.group(2), 16)); reg = None; continue
            m = REG.match(line)
            if m:
                reg = (int(m.group(1), 16), int(m.group(2), 16)); continue
            m = FN.match(line)
            if m:
                if hdr: labels.setdefault(hdr[0], m.group(1)); names.setdefault(hdr[0], set()).add(m.group(1))
                defined = set(); continue
            m = LBL.match(line)
            if m:
                n = m.group(1); defined.add(n)
                h = re.search(r'_([0-9A-Fa-f]{6})$', n)
                if h:                                               # its address is in its name
                    labels.setdefault(int(h.group(1), 16), n); names.setdefault(int(h.group(1), 16), set()).add(n)
                else: pend.append(n)                                # else: the next instruction's
                continue
            m = ITR.match(line)
            if m:
                a = int(m.group(2), 16)
                for n in pend: labels.setdefault(a, n); names.setdefault(a, set()).add(n)
                pend = []
                c = m.group(1)
                if 'switch (' in c:
                    switches.setdefault(a, sorted({int(x, 16) for x in CASE.findall(c)}))
                if cheat is not None:                               # recomp.json "cheats": checked apart, against
                    cheats.append((cheat, a, c, reg or hdr, defined)); continue   # the cheat's own bytes, not the ROM's
                blocks.append((a, c, m.group(3).strip(), reg or hdr, defined))
    for a in list(names):                          # a target may also have been named loc_ by a jump to it
        names[a].add(f'loc_{a:06X}')
    return blocks, labels, switches, names, cheats


def nocomment(c):
    """the statement as the compiler sees it: C comments (a callee's name, "switch via ...") compile to nothing"""
    return re.sub(r'\s*/\*.*?\*/', '', c)


def fix(line, defined):
    """generate.py's per-function pass on a translated line (CodeGenerator: the gotos to a label the function does not
    define become calls, a call that returns becomes a tail call, a JSR returns when its callee did)"""
    m = re.search(r'goto ((?:loc|sub|jt|vec|main_game_entry)_?([0-9A-Fa-f]+));', line)
    if m and m.group(1) not in defined:
        line = line.replace(f'goto {m.group(1)};', f'{{ func_table_call(0x{int(m.group(2), 16):06X}); return; }}')
    line = re.sub(r'func_table_call\(([^;]*)\); return;', r'func_table_tail(\1); return;', line)
    return re.sub(r'(?<!!)func_table_jsr\(([^;]*)\);', r'if (!func_table_jsr(\1)) return;', line)


def main():
    t = sys.argv[1]
    show = int(sys.argv[sys.argv.index('--show') + 1]) if '--show' in sys.argv else 8
    g = os.path.join(REPO, 'games', t)
    src = os.path.join(g, 'src', 'recomp')
    blocks, labels, switches, names, cheats = parse(src)
    hint = {}
    for a, _, asm, *_ in blocks: hint.setdefault(a, asm)
    enc = code2bin.assemble(list(hint.items()))   # candidate bytes per address, from the comment (a hint)
    rest = open(os.path.join(src, 'rom_rest.bin'), 'rb').read()
    cand = bytearray(rest)
    for a, b in enc.items(): cand[a:a + len(b)] = b

    from capstone import Cs, CS_ARCH_M68K, CS_MODE_M68K_000
    import m68k_decode
    import generate
    from analyze import GenesisROM, M68KAnalyzer
    rom = GenesisROM.__new__(GenesisROM)          # the translator's ROM: the candidate image, never the player's
    rom.data, rom.size = bytes(cand), len(cand)
    rom._parse_header(); rom._parse_vectors()
    cfg = json.load(open(os.path.join(g, 'recomp.json')))
    tr = generate.M68KTranslator(rom, labels)
    tr.hooks = {int(k, 16): v for k, v in (cfg.get('hooks') or {}).items()}
    tr.cheat_sites = {}; tr.cheat_names = []; tr.orig_data = rom.data
    tr.pc_switches = switches
    md = Cs(CS_ARCH_M68K, CS_MODE_M68K_000)
    # the names in the C (readable.py): the translator's output gets the same names before it is compared
    import readable
    nm = readable.Names(g)
    def same(x, c): return x is not None and nocomment(nm.apply(x)) == nocomment(c)

    ok_at, bad_at, bad = {}, set(), []
    for a, c, asm, (rs, re_), defined in blocks:
        b = enc.get(a)
        mine = None
        if b is not None:
            d = m68k_decode.decode(md, b + bytes(10), a)
            if d and d[2] == len(b):
                mn, op, _, raw = d
                op = M68KAnalyzer._fix_pc_base(op, raw)    # as the analyzer: the 68000's PC base for MOVEM/BTST #n
                def once():
                    for ln in tr.translate_instruction(a, mn, op, bytes(raw), rs, re_):
                        m = ITR.match(ln)
                        if m and int(m.group(2), 16) == a: return fix(m.group(1), defined)
                mine = once()
                if not same(mine, c):
                    # a label is a name, global context: the analyzer's choice among an address's names
                    # (a function's, or loc_ from a jump to it) decides goto vs call before the per-function
                    # pass - try the other names the C gives the target
                    for tg in {int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{6})', c)}:
                        keep = labels.get(tg)
                        for n in sorted(names.get(tg, set()) | {f'loc_{tg:06X}'}):
                            if n == keep: continue
                            labels[tg] = n; alt = once()
                            if same(alt, c): mine = alt; break
                        if keep is None: labels.pop(tg, None)
                        else: labels[tg] = keep
                        if same(mine, c): break
        if same(mine, c):
            ok_at.setdefault(a, b)
        else:
            bad_at.add(a); bad.append((a, asm, c, mine))
    # each cheat's patched side: the translator's C for the cheat's own bytes (recomp.json), in the same context
    cl = list((cfg.get('cheats') or {}).values()); cheat_bad = []
    for n, a, c, (rs, re_), defined in cheats:
        hx = cl[n].get(f'0x{a:06X}') if n < len(cl) else None
        d = m68k_decode.decode(md, bytes.fromhex(hx) + bytes(10), a) if hx else None
        mine = None
        if d:
            mn, op, _, raw = d
            op = M68KAnalyzer._fix_pc_base(op, raw)
            for ln in tr.translate_instruction(a, mn, op, bytes(raw), rs, re_):
                m = ITR.match(ln)
                if m and int(m.group(2), 16) == a: mine = fix(m.group(1), defined); break
        if not same(mine, c): cheat_bad.append((a, c, mine))
    img = bytearray(rest)
    for a, b in ok_at.items():
        if a not in bad_at: img[a:a + len(b)] = b
    cf = json.load(open(os.path.join(g, 'sidebyside.json')))
    roms = os.environ.get('PS_ROMS', os.path.join(os.path.dirname(REPO), 'roms'))
    orig = open(os.path.join(roms, cf['rom']), 'rb').read()   # read only now, to compare
    # the names header: each name the exact literal the translator wrote (D0..A7 the registers)
    hp = os.path.join(src, 'recomp_names.h')
    defs = dict(re.findall(r'^#define (\w+) (.+)$', open(hp).read(), re.M)) if os.path.exists(hp) else {}
    want = {**{f'D{i}': f'g_m68k.d[{i}]' for i in range(8)}, **{f'A{i}': f'g_m68k.a[{i}]' for i in range(8)}, **nm.used}
    defs.pop('RECOMP_NAMES_H', None)
    names_bad = sorted({n for n in want if defs.get(n) != want[n]} | {n for n in defs if n not in want}) if (defs or nm.used) else []
    ident = bytes(img) == orig and not names_bad and not cheat_bad
    h = hashlib.sha1(img).hexdigest()
    n_at = len({a for a, *_ in blocks})
    print(f'{t}: {len(blocks)} C statements ({n_at} addresses); {len(blocks) - len(bad)} reproduced exactly by the '
          f'translator from their bytes, {len(bad)} not ({len(bad_at)} addresses); ROM from the C: sha1 {h} - '
          + ('IDENTICAL to the ROM' if ident else 'differs')
          + (f'; names header: {len(nm.used)} names as their literals' if defs else '')
          + (f'; cheats: {len(cheats) - len(cheat_bad)} of {len(cheats)} patched statements are their cheat bytes' if cheats else ''))
    for a, c, mine in cheat_bad[:show]:
        print(f'  cheat ${a:06X}\n    C file:  {c[:230]}\n    from it: {(mine or "(no C)")[:230]}')
    for n in names_bad[:show]:
        print(f'  name {n}: header {defs.get(n)!r}, the C {want.get(n)!r}')
    for a, asm, c, mine in bad[:show]:
        print(f'  ${a:06X} {asm}\n    C file:  {c[:230]}\n    from it: {(mine or "(no C)")[:230]}')
    os.makedirs(os.path.join(g, 'build'), exist_ok=True)
    json.dump({'statements': len(blocks), 'addresses': n_at, 'mismatch': ['%06X' % a for a in sorted(bad_at)],
               'identical': ident, 'names_bad': names_bad, 'sha1': h}, open(os.path.join(g, 'build', 'c2bin.json'), 'w'), indent=0)
    return 0 if ident else 1


if __name__ == '__main__':
    sys.exit(main())
