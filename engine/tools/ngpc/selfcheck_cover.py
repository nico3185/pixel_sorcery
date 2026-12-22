#!/usr/bin/env python3
"""Self-check the port on the teleport coverage runs (ngp_teleport_cover.py): each run's pads, level poke and
teleports replayed on the reference and on the port, RAM compared at every poll (selfcheck.py).

    python3 selfcheck_cover.py shp --rom roms/shp.ngc [--levels A,B] [--seeds 1] [--jobs 2]
"""
import argparse
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, HERE)
from ngp_teleport_cover import TITLES, run_env


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('title')
    ap.add_argument('--rom', required=True)
    ap.add_argument('--ref', default=os.path.join(ROOT, 'build-ngpc', 'ngp_ref'))
    ap.add_argument('--port')
    ap.add_argument('--levels')
    ap.add_argument('--seeds', type=int, default=1)
    ap.add_argument('--first-seed', type=int, default=1)
    ap.add_argument('--frames', type=int, default=12000)
    ap.add_argument('--every', type=int, default=90)
    ap.add_argument('--jobs', type=int, default=2)
    a = ap.parse_args()
    port = a.port or os.path.join(ROOT, 'games', a.title, 'build', '%s_oracle' % a.title)
    cover = os.path.join(ROOT, 'games', a.title, 'build', 'cover')
    lv = TITLES[a.title]['levels']
    names = a.levels.split(',') if a.levels else list(lv)
    jobs = [(n, lv[n], s) for n in names for s in range(a.first_seed, a.first_seed + a.seeds)]

    def one(job):
        n, level, seed = job
        tag = os.path.join(cover, 'tele-%s-%d' % (n, seed))
        cmd = [sys.executable, os.path.join(HERE, 'selfcheck.py'), '--ref', a.ref, '--port', port, '--rom', a.rom,
               '--frames', str(a.frames), '--pads', tag + '.pads', '--out', tag + '.sc']
        for k, v in run_env(a.title, level, seed, a.every).items():
            cmd += ['--env', '%s=%s' % (k, v)]
        r = subprocess.run(cmd, capture_output=True, text=True)
        return job, r.returncode, r.stdout.strip()

    bad = 0
    with ThreadPoolExecutor(a.jobs) as ex:
        for (n, level, seed), rc, out in ex.map(one, jobs):
            print('%-5s seed %d: %s' % (n, seed, out))
            bad += rc != 0
    print('%d of %d runs MATCH' % (len(jobs) - bad, len(jobs)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
