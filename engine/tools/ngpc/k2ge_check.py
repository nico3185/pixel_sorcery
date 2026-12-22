#!/usr/bin/env python3
"""Our K2GE renderer (engine/ngpc/src/k2ge.c) against the reference core's, frame by frame, pixel for pixel.

Runs the playable build headless (`<title> --headless`) with NGP_K2GE_CHECK: both renderers draw every scanline of
every frame and the pictures are compared. Runs: the attract demo from power-on (--attract frames, no input), then
each act's teleport coverage run (ngp_teleport_cover.py's pads, level poke and teleports: the act's start and far
along it). Prints per run the frames compared and the pixel-identical ones; differing frames are listed in
OUT/<run>.k2ge, the first 20 of each run as PNG pairs in OUT/<run>.diff/ (--diff).

    python3 k2ge_check.py shp --rom roms/shp.ngc [--levels NSI1,..] [--frames 12000] [--jobs 2]
"""
import argparse
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, HERE)
from ngp_teleport_cover import TITLES, run_env, pads


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('title')
    ap.add_argument('--rom', required=True)
    ap.add_argument('--exe')
    ap.add_argument('--levels')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--frames', type=int, default=12000)
    ap.add_argument('--attract', type=int, default=6000)
    ap.add_argument('--every', type=int, default=90)
    ap.add_argument('--jobs', type=int, default=2)
    ap.add_argument('--diff', action='store_true')
    ap.add_argument('--out')
    a = ap.parse_args()
    exe = a.exe or os.path.join(ROOT, 'games', a.title, 'build', a.title)
    out = a.out or os.path.join(ROOT, 'games', a.title, 'build', 'k2ge')
    os.makedirs(out, exist_ok=True)
    lv = TITLES[a.title]['levels']
    names = a.levels.split(',') if a.levels else list(lv)
    runs = [('attract', None)] + [(n, lv[n]) for n in names]

    def one(run):
        name, level = run
        env = dict(os.environ)
        tag = os.path.join(out, name)
        frames = a.attract
        if level is not None:
            env.update(run_env(a.title, level, a.seed, a.every))
            with open(tag + '.pads', 'w') as f:
                f.write('\n'.join('%02X' % v for v in pads(a.title, a.seed, a.frames)) + '\n')
            env['PS_POLL_REPLAY'] = tag + '.pads'
            frames = a.frames
        env['NGP_K2GE_CHECK'] = tag + '.k2ge'
        if a.diff:
            os.makedirs(tag + '.diff', exist_ok=True)
            env['NGP_K2GE_DIFF'] = tag + '.diff'
        subprocess.run([exe, '--headless', a.rom, str(frames)], env=env, capture_output=True, text=True)
        last = open(tag + '.k2ge').read().strip().splitlines()[-1].split()
        return name, int(last[1]), int(last[3])

    tot = same = 0
    with ThreadPoolExecutor(a.jobs) as ex:
        for name, n, ok in ex.map(one, runs):
            print('%-8s %6d frames, %6d pixel-identical%s' % (name, n, ok, '' if n == ok else '  (%d differ: %s.k2ge)' % (n - ok, name)))
            tot += n
            same += ok
    print('total: %d frames compared, %d pixel-identical, %d differing' % (tot, same, tot - same))
    return 0 if tot == same else 1


if __name__ == '__main__':
    sys.exit(main())
