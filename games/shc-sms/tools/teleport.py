#!/usr/bin/env python3
"""teleport.py ROM.sms [--seeds 1,2] [--secs 600] [--jobs 2] [--out DIR]: SHC-SMS's code beyond the recordings, on
the reference tracer (sms_ref) - the Mega Drive's teleport_cover.py for the Master System.

Each run replays pads/level1.txt up to Turquoise Hill act 1 (poll 1900), then scripted play (running right, jumps, a few
turns and crouches) while PS_TELEPORT (sms_poll.c) hops Sonic forward every 180 polls - relative hops that glide
(PS_TELE_REL, PS_TELE_GLIDE: the level map streams around the camera), so the runs go act to act. RAM, found by dumps
along pads/level1.txt: Sonic's object x $C1511 / y $C1514 (integer bytes after the fraction), camera $C1174 / $C1176,
lives $C1299 (refilled at each hop), $C1283 nonzero in a level ($0F; 0 on the title and during a death). Per run:
SMS_PCS and SMS_FLOW, for engine/tools/sms/sms_seeds.py --flow F --pcs P. Replays: selfcheck.py with the same --env.
"""
import argparse, os, random, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

G = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(G))
ENV = {'PS_TELE_REL': '64,320,-24,0', 'PS_TELE_GLIDE': '6', 'PS_TELE_NOCAM': '1', 'PS_TELE_SET': 'C1299=03'}
TELE = 'C1511,C1514,C1174,C1176,3FFF,0800,180,{seed},1900,C1283'


def play(seed, n):
    r = random.Random(seed); out = []
    while len(out) < n:
        k = r.randint(20, 90); v = 0x08 if r.random() < 0.85 else 0x04
        if r.random() < 0.2: v |= 0x02
        jump = r.random() < 0.6
        out += ['%02X' % (v | (0x10 if jump and i < 8 else 0)) for i in range(k)]
    return out[:n]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rom')
    ap.add_argument('--seeds', default='1,2')
    ap.add_argument('--secs', type=int, default=600)
    ap.add_argument('--jobs', type=int, default=2)
    ap.add_argument('--out', default=os.path.join(G, 'build', 'cover'))   # kpi.py reads the .pcs maps there
    a = ap.parse_args()
    ref = os.path.join(G, 'build', 'sms_build', 'sms_ref')
    os.makedirs(a.out, exist_ok=True)
    start = os.path.join(a.out, 'level1.polls')
    subprocess.run([sys.executable, os.path.join(ROOT, 'engine', 'tools', 'sms', 'pads.py'),
                    os.path.join(G, 'pads', 'level1.txt'), '-o', start], check=True)
    st = open(start).read().splitlines()[:1900]

    def run(seed):
        base = os.path.join(a.out, f'r{seed}'); n = len(st) + a.secs * 60
        open(base + '.polls', 'w').write('\n'.join(st + play(seed, a.secs * 60)) + '\n')
        env = {**os.environ, **ENV, 'PS_TELEPORT': TELE.format(seed=seed), 'PS_POLL_REPLAY': base + '.polls',
               'PS_POLL_STOP': str(n - 1), 'SMS_PCS': base + '.pcs', 'SMS_FLOW': base + '.flow'}
        subprocess.run([ref, a.rom, str(n)], env=env, capture_output=True, timeout=7200)
        return seed, sum(1 for _ in open(base + '.pcs')) if os.path.exists(base + '.pcs') else 0

    with ThreadPoolExecutor(a.jobs) as ex:
        for sd, k in ex.map(run, [int(s) for s in a.seeds.split(',')]):
            print(f'seed {sd}: {k} instruction addresses executed', flush=True)


if __name__ == '__main__':
    main()
