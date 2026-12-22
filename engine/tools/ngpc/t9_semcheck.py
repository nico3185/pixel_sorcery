#!/usr/bin/env python3
"""Per-statement check of the NGPC translator: every generated C statement against the reference core's TLCS-900/H
interpreter from random machine states (engine/ngpc/src/t9_semcheck_main.c).

Writes one C function per instruction (the statement t9_generate.py emits for it, with T9_SEMCHECK: the state
count recorded, control leaving after it), builds them with the reference core and runs: registers, flags, F',
successor pc, RAM and state count must be equal after the core's instruction and after the statement.

    python3 t9_semcheck.py rom.ngc --list converted.txt [--states 16] [--out dir] [--core build-ngpc]
    (--list: "ADDR LEN" lines, t9_generate.py --list; or ngp_ref NGP_PCS maps with --pcs)
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, HERE)
from tlcs900_decode import Memory, mnemonic
from t9_generate import translate


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rom')
    ap.add_argument('--list', action='append', default=[])
    ap.add_argument('--states', type=int, default=16)
    ap.add_argument('--seed', default='0x9E3779B97F4A7C15')
    ap.add_argument('--out', default=os.path.join(ROOT, 'build-ngpc', 'semcheck'))
    ap.add_argument('--core', default=os.path.join(ROOT, 'build-ngpc'))
    a = ap.parse_args()
    mem = Memory(open(a.rom, 'rb').read())
    addrs = set()
    for p in a.list:
        for line in open(p):
            x = int(line.split()[0], 16)
            if 0x200000 <= x < 0xFF0000:
                addrs.add(x)
    os.makedirs(a.out, exist_ok=True)
    src = ['#define T9_SEMCHECK 1', '#include <ngpc/t9.h>', '#include <stddef.h>']
    tab = []
    skipped = 0
    for x in sorted(addrs):
        ins = mem.decode(x)
        c = translate(ins, {'labels': set()})
        if c is None:
            skipped += 1
            continue
        src.append('static int t_%06X(void) { %s return 0; }' % (x, c))
        tab.append('    { 0x%06X, t_%06X, "%s" },' % (x, x, mnemonic(ins).replace('"', "'")))
    src.append('struct sc_test { uint32_t addr; int (*f)(void); const char *text; };')
    src.append('const struct sc_test sc_tests[] = {')
    src += tab
    src.append('};')
    src.append('const size_t sc_ntests = %d;' % len(tab))
    cfile = os.path.join(a.out, 'sc_tests.c')
    open(cfile, 'w').write('\n'.join(src) + '\n')
    ngpc = os.path.join(ROOT, 'engine', 'ngpc')
    ext = os.path.join(ROOT, 'engine', 'ext', 'beetle-ngp')
    exe = os.path.join(a.out, 't9_semcheck')
    inc = ['-I' + os.path.join(ngpc, 'include'), '-I' + ext, '-I' + os.path.join(ext, 'mednafen'),
           '-I' + os.path.join(ext, 'mednafen', 'include'), '-I' + os.path.join(ext, 'libretro-common', 'include'),
           '-DINLINE=inline', '-DWANT_16BPP', '-DFRONTEND_SUPPORTS_RGB565']
    cmd = ['c++', '-x', 'c', '-O1', '-w'] + inc + [cfile, os.path.join(ngpc, 'src', 't9_semcheck_main.c'), '-x', 'none',
           os.path.join(a.core, 'libngp_core.a'), '-o', exe]
    subprocess.run(cmd, check=True)
    print('t9_semcheck: %d statements (%d instructions not translated)' % (len(tab), skipped), flush=True)
    r = subprocess.run([exe, a.rom, str(a.states), a.seed])
    return r.returncode


if __name__ == '__main__':
    sys.exit(main())
