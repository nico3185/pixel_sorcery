#!/usr/bin/env python3
"""semcheck.py TITLE [--trials N] [--jobs J] [--only HEXADDR,...]: every distinct C statement of a title run against the
68000 - the second half of the proof (c2bin.py: the C says exactly the original's instructions; this: what the C
does is what the 68000 does).

Each distinct ITRACE statement in games/TITLE/src/recomp/*.c (as generated: the same text compiled with the same
m68k.h; a goto becomes "go to that label's address") is a case; engine/tools/semcheck/harness.c runs it and Genesis
Plus GX's 68000 (the core the self-checks compare with) on one instruction - its bytes from the ROM, which c2bin.py
showed is the C's own image - from N random states (registers with edge values, X N Z V C, 16 MB of random memory),
and compares registers, SR, the next PC and every byte written. Writes build/semcheck/TITLE/ and prints the
statements that differ.
"""
import argparse, glob, json, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import c2bin   # noqa: E402
REPO = c2bin.REPO
GPGX = os.path.join(REPO, 'engine/ext/Genesis-Plus-GX/core')
CHUNK = 1500


def cstr(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('title'); ap.add_argument('--trials', type=int, default=64); ap.add_argument('--jobs', type=int, default=os.cpu_count())
    ap.add_argument('--only', default='')
    a = ap.parse_args()
    g = os.path.join(REPO, 'games', a.title)
    blocks, labels, switches, names, _cheats = c2bin.parse(os.path.join(g, 'src', 'recomp'))
    addr_of = {}
    for ad, ns in names.items():
        for n in ns: addr_of.setdefault(n, ad)
    rom = open(os.path.join(os.environ.get('PS_ROMS', os.path.join(os.path.dirname(REPO), 'roms')),
                            json.load(open(os.path.join(g, 'sidebyside.json')))['rom']), 'rb').read()
    conv = {}
    import code2bin
    for f in glob.glob(os.path.join(g, 'src', 'recomp', '*.c')):      # the original side of a cheat site (c2bin.py
        txt = code2bin.original(open(f, errors='replace').read())        # checks the patched side against its bytes)
        for m in re.finditer(r'ITRACE\(0x([0-9A-Fa-f]+)\);.*?/\* asm: (.*?) \*/', txt):
            conv.setdefault(int(m.group(1), 16), m.group(2))
    only = {int(x, 16) for x in a.only.split(',') if x}
    seen, cases = set(), []
    import code2bin
    lens = {}
    for ad, c, asm, *_ in blocks:
        if only and ad not in only: continue
        if c in seen: continue
        seen.add(c); cases.append((ad, c, asm))
    # instruction lengths: the C's own instruction (code2bin's encoding of each address)
    enc = code2bin.assemble(sorted({(ad, conv[ad]) for ad, _, _ in cases}))
    out = os.path.join(REPO, 'build', 'semcheck', a.title); os.makedirs(out, exist_ok=True)
    for f in glob.glob(os.path.join(out, 'cases_*.c')): os.remove(f)
    files = []
    for k in range(0, len(cases), CHUNK):
        part = cases[k:k + CHUNK]; fn = os.path.join(out, f'cases_{k // CHUNK:04d}.c'); files.append(fn)
        with open(fn, 'w') as w:
            w.write('#include "recomp_common.h"\n'
                    'bool m68k_rte(uint32_t *pc); void recomp_m68k_exception(uint8_t v); void m68k_interp_run(uint32_t pc);\n'
                    'extern uint32_t g_func_resume_pc;\n'
                    'typedef struct { void (*fn)(void); uint32_t addr; uint8_t len; uint8_t bytes[10]; const char *src; } Case;\n')
            for i, (ad, c, asm) in enumerate(part):
                gotos = sorted(set(re.findall(r'goto (\w+);', c)))
                body = ''.join(f' {n}: func_table_tail(0x{addr_of.get(n, int(n[-6:], 16) if re.search(r"_[0-9A-Fa-f]{6}$", n) else 0):06X}); return;' for n in gotos)
                w.write(f'void case_{k + i}(void) {{ {c} return;{body} }}\n')
            w.write(f'const Case cases_{k // CHUNK}[] = {{\n')
            for i, (ad, c, asm) in enumerate(part):
                b = enc.get(ad, rom[ad:ad + 2])
                w.write(f' {{ case_{k + i}, 0x{ad:06X}, {len(b)}, {{{",".join(str(x) for x in b)}}}, {cstr(asm)} }},\n')
            w.write('};\n')
    with open(os.path.join(out, 'table.c'), 'w') as w:
        w.write('#include <stdint.h>\ntypedef struct { void (*fn)(void); uint32_t addr; uint8_t len; uint8_t bytes[10]; const char *src; } Case;\n')
        nchunks = len(files)
        for j in range(nchunks): w.write(f'extern const Case cases_{j}[];\n')
        w.write(f'Case cases[{len(cases)}]; const int ncases = {len(cases)};\n')
        w.write('__attribute__((constructor)) static void fill(void) { int n = 0;\n')
        for j in range(nchunks):
            cnt = min(CHUNK, len(cases) - j * CHUNK)
            w.write(f'  for (int i = 0; i < {cnt}; i++) cases[n++] = cases_{j}[i];\n')
        w.write('}\n')
    inc = ['-I' + os.path.join(REPO, 'engine/include'), '-I' + os.path.join(REPO, 'engine/tools/semcheck'),
           '-I' + GPGX, '-I' + GPGX + '/m68k', '-I' + GPGX + '/z80', '-I' + GPGX + '/sound', '-I' + GPGX + '/cart_hw',
           '-I' + GPGX + '/cart_hw/svp', '-I' + GPGX + '/cd_hw', '-I' + GPGX + '/input_hw', '-I' + GPGX + '/ntsc',
           '-I' + os.path.join(REPO, 'engine/src')]
    case_inc = ['-I' + os.path.join(g, 'src', 'recomp')]           # recomp_common.h: the title's own helpers
    defs = ['-DLSB_FIRST', '-DUSE_32BPP_RENDERING', '-DHAVE_NO_SPRITE_LIMIT']
    def cc(src, o, extra=()):
        r = subprocess.run(['cc', '-O1', '-w', '-c', src, '-o', o, *defs, *inc, *extra], capture_output=True, text=True)
        if r.returncode: sys.exit(f'{src}: {r.stderr[:3000]}')
        return o
    objs = list(ThreadPoolExecutor(a.jobs).map(lambda f: cc(f, f[:-2] + '.o', case_inc), files))
    objs += [cc(os.path.join(out, 'table.c'), os.path.join(out, 'table.o')),
             cc(os.path.join(HERE, 'semcheck', 'harness.c'), os.path.join(out, 'harness.o')),
             cc(os.path.join(GPGX, 'm68k', 'm68kcpu.c'), os.path.join(out, 'm68kcpu.o'))]
    exe = os.path.join(out, 'semcheck')
    r = subprocess.run(['cc', '-o', exe, *objs], capture_output=True, text=True)
    if r.returncode: sys.exit(r.stderr[:3000])
    print(f'{a.title}: {len(cases)} distinct C statements ({len({ad for ad, _, _ in cases})} instructions), '
          f'{a.trials} random states each', flush=True)
    sys.exit(subprocess.run([exe, str(a.trials), '3']).returncode)


if __name__ == '__main__':
    main()
