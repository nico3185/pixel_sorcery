#!/usr/bin/env python3
"""gluecheck.py TITLE: the generated C between the instructions - what runs next is what the 68000 runs next.

c2bin.py proves each ITRACE statement is its instruction, semcheck.py that it does what the 68000 does; the lines
around them (function entries, labels, the order of statements, the fall-through at a function's end, the resume
switch after a JSR) decide where execution goes on, and are checked here, from the C alone:
  1. entry: a function entered at $S starts at the instruction at $S (its first statement, or a goto to the
     label of $S);
  2. labels: a label stands right before the instruction at its address (gotos land where the branch goes);
  3. sequence: a statement whose instruction can go on to the next one (not BRA/JMP/RTS/RTE/RTR, not an
     instruction left to the interpreter, which returns) is followed by the instruction at its address + its
     length - or, at the function's end, by func_table_tail of that address;
  4. resume: each "case $R: goto L" has L at $R;
  5. region: every statement inside its function's region.
Lengths: each instruction's own encoding (code2bin.assemble of the C's instructions: the ROM, c2bin.py showed).
Writes games/TITLE/build/gluecheck.json.
"""
import json, os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import c2bin, code2bin   # noqa: E402

HDR, REG, FN, LBL = c2bin.HDR, c2bin.REG, c2bin.FN, c2bin.LBL
ITR = re.compile(r'^\s*(?:\{ .*? \} /\* hook \*/\s*)?ITRACE\(0x([0-9A-Fa-f]+)\);.*?/\* asm: (.*?) \*/\s*$')
INTERP = re.compile(r'^\s*\{ m68k_interp_run\(0x([0-9A-Fa-f]+)\); return; \}')
TAIL = re.compile(r'^\s*(?:\{ )?func_table_tail\(0x([0-9A-Fa-f]+)\);')
GOTO = re.compile(r'^\s*goto (\w+);\s*$')
CASE = re.compile(r'^\s*case 0x([0-9A-Fa-f]+): goto (\w+);')
STOP = re.compile(r'^(bra|jmp|rts|rte|rtr)\b')


def main():
    t = sys.argv[1]
    g = os.path.join(c2bin.REPO, 'games', t)
    src = os.path.join(g, 'src', 'recomp')
    blocks, labels, switches, names, _cheats = c2bin.parse(src)
    addr_of = {}
    for a, ns in names.items():
        for n in ns: addr_of.setdefault(n, a)
    hint = {}
    for a, _, asm, *_ in blocks: hint.setdefault(a, asm)
    ln = {a: len(b) for a, b in code2bin.assemble(list(hint.items())).items()}

    def where(n):
        h = re.search(r'_([0-9A-Fa-f]{6})$', n)
        return int(h.group(1), 16) if h else addr_of.get(n)

    errs, nfn, nseq, nlab = [], 0, 0, 0
    import glob
    for f in sorted(glob.glob(os.path.join(src, '*.c'))):
        lines = open(f, errors='replace').read().split('\n')
        hdr = reg = None
        i = 0
        while i < len(lines):
            m = HDR.match(lines[i])
            if m: hdr = (int(m.group(1), 16), int(m.group(2), 16)); reg = None; i += 1; continue
            m = REG.match(lines[i])
            if m: reg = (int(m.group(1), 16), int(m.group(2), 16)); i += 1; continue
            m = FN.match(lines[i])
            if not m or not hdr: i += 1; continue
            name, start = m.group(1), hdr[0]; rs, re_ = reg or hdr; nfn += 1
            i += 1; body = []
            while i < len(lines) and lines[i] != '}':
                body.append(lines[i]); i += 1
            # items: ('I', addr, asm) instruction, ('X', addr) interpreted, ('L', name), ('T', addr) tail, ('G', name) goto
            items, cases, entry_goto = [], [], None
            in_resume = False
            in_cheat = False                       # a cheat site's patched side (c2bin.py checks it against the cheat's
            for b in body:                         # bytes); the original side is the 68000's path
                if c2bin.CHEAT.match(b): in_cheat = True; continue
                if in_cheat:
                    if c2bin.ELSE.match(b): in_cheat = False
                    continue
                if b.strip().startswith('if (g_func_resume_pc)'): in_resume = True; continue
                if in_resume:
                    mc = CASE.match(b)
                    if mc: cases.append((int(mc.group(1), 16), mc.group(2)))
                    if b.strip() == '}' and not b.startswith('        '): in_resume = False
                    continue
                mi = ITR.match(b)
                if mi: items.append(('I', int(mi.group(1), 16), mi.group(2).strip())); continue
                mx = INTERP.match(b)
                if mx: items.append(('X', int(mx.group(1), 16))); continue
                ml = LBL.match(b)
                if ml: items.append(('L', ml.group(1))); continue
                mt = TAIL.match(b)
                if mt: items.append(('T', int(mt.group(1), 16))); continue
                mg = GOTO.match(b.split(' /*')[0])
                if mg:
                    if not items: entry_goto = mg.group(1)
                    else: items.append(('T', where(mg.group(1)) or -1))     # the jump to where the 68000 goes on
                    continue
            first = next((it for it in items if it[0] in 'IX'), None)
            # 1. entry
            if first:
                if entry_goto is not None:
                    if where(entry_goto) != start: errs.append(f'{name}: entered at ${start:06X}, goto {entry_goto}')
                elif first[1] != start: errs.append(f'{name}: entered at ${start:06X}, first instruction ${first[1]:06X}')
            # 2. labels, 3. sequence, 5. region
            for k, it in enumerate(items):
                if it[0] == 'L':
                    nxt = next((x for x in items[k + 1:] if x[0] in 'IX'), None)
                    w = where(it[1]); nlab += 1
                    if nxt is None or w != nxt[1]:
                        errs.append(f'{name}: label {it[1]} (${w or 0:06X}) before ' + (f'${nxt[1]:06X}' if nxt else 'nothing'))
                if it[0] in 'IX' and not (rs <= it[1] < re_):
                    errs.append(f'{name}: ${it[1]:06X} outside its region ${rs:06X}-${re_:06X}')
                if it[0] == 'I' and not STOP.match(it[2]):
                    want = it[1] + ln.get(it[1], 0); nseq += 1
                    nxt = next((x for x in items[k + 1:] if x[0] in 'IXT'), None)
                    if a_ok := (nxt is not None and nxt[1] == want and ln.get(it[1])):
                        continue
                    errs.append(f'{name}: ${it[1]:06X} {it[2]} goes on to ' + (f'${nxt[1]:06X}' if nxt else 'nothing')
                                + f', the 68000 to ${want:06X}')
            # 4. resume
            for r, l in cases:
                if where(l) != r: errs.append(f'{name}: resume case ${r:06X} goes to {l}')
    print(f'{t}: {nfn} functions, {nseq} statements that go on to the next, {nlab} labels: '
          + ('all as the 68000' if not errs else f'{len(errs)} differ'))
    for e in errs[:20]: print('  ' + e)
    os.makedirs(os.path.join(g, 'build'), exist_ok=True)
    json.dump({'functions': nfn, 'sequence': nseq, 'labels': nlab, 'errors': errs},
              open(os.path.join(g, 'build', 'gluecheck.json'), 'w'), indent=0)
    return 1 if errs else 0


if __name__ == '__main__':
    sys.exit(main())
