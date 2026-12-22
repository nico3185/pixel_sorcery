#!/usr/bin/env python3
"""Teleport coverage for a Neo Geo Pocket Color title (the Mega Drive's teleport_cover.py, NGPC side).

Each run starts a new game at a chosen level (the title's level poke, PS_POKE), then plays (running right, jumps,
crouches: pseudo-random from the run's seed) on the reference tracer ngp_ref while PS_TELEPORT (ngp_poll.c) moves
the player forward along the act every EVERY frames - code far along each level runs (objects, events, bosses, the
act's end). The player's and camera's RAM words were found by dump-and-correlate (find_camera_ngpc.py) and confirmed
by teleporting; see TITLES. Each run writes its pads, executed-code map and control-flow log into OUT; --merge adds
the flows' entries to the title's recomp.json seeds (ngp_seeds.py). Then regenerate (t9_generate.py) and self-check
(selfcheck.py with the run's pads and PS_* settings: a teleported run replays identically on the port).

    python3 ngp_teleport_cover.py shp --rom roms/shp.ngc --seeds 2 --frames 12000 --jobs 2 [--merge]
"""
import argparse
import os
import random
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, HERE)

# SHP. RAM found by find_camera_ngpc.py on a recorded play of Neo South Island 1 and confirmed by
# teleporting: Sonic x $671A, y $671E (integer words of 16.16 positions; $6700/$6702 are display copies), camera x
# $67BC, y $67BE, lives $67AF (held at 9: no game over mid-run). Level select: the game-flow task at $499C spawns the
# level task with its byte +12 ($49A8) as the level number (code $23B42C: LD A,(XIZ+12) / LD (XIY+12),A; the level
# task copies it to $67D2 at $39E1AE); written at poll 904 of the start pads (after the menu has read its choice
# from the same byte, before the spawn) it starts that level: 0/1 Neo South Island, 2/3 Secret Plant, 4/5 Cosmic
# Casino, 6/7 Aquatic Relix, 8/9 Sky Chase, 10/11 Aerobase, 12/13 Gigantic Angel. A far jump lands where the level's
# collision map is not loaded (Sonic falls through and dies), so the hops glide (PS_TELE_GLIDE) and the camera follows.
TITLES = {
    'shp': {
        'start': [(800, 6, 0x10), (900, 6, 0x10), (1000, 6, 0x10)],   # title: A (menu), A (start), A
        'play_from': 1100,
        'level_poke': '904:49A8={level:02X}',
        'levels': {'NSI1': 0, 'NSI2': 1, 'SPL1': 2, 'SPL2': 3, 'CC1': 4, 'CC2': 5, 'AR1': 6, 'AR2': 7,
                   'SC1': 8, 'SC2': 9, 'AB1': 10, 'AB2': 11, 'GA1': 12, 'GA2': 13},
        'env': {'PS_TELEPORT': '671A,671E,67BC,67BE,3FFF,0800,{every},{seed},1150', 'PS_TELE_REL': '64,320,-24,0',
                'PS_TELE_GLIDE': '6', 'PS_TELE_NOCAM': '1', 'PS_TELE_SET': '67AF=09'},
    },
}


def pads(title, seed, frames):
    t = TITLES[title]
    rnd = random.Random(seed)
    out = [0] * frames
    for at, n, v in t['start']:
        for i in range(at, min(frames, at + n)):
            out[i] = v
    f = t['play_from']
    while f < frames:
        n = rnd.randint(20, 90)
        v = 0x08 if rnd.random() < 0.85 else 0x04            # right, sometimes left
        if rnd.random() < 0.25:
            v |= 0x02                                         # down: crouch / roll
        jump = rnd.random() < 0.6
        for i in range(f, min(frames, f + n)):
            out[i] = v | (0x10 if jump and (i - f) < 12 else 0)
        f += n
    return out


def run_env(title, level, seed, every):
    t = TITLES[title]
    env = {k: v.format(every=every, seed=seed) for k, v in t['env'].items()}
    env['PS_POKE'] = t['level_poke'].format(level=level)
    return env


def run_one(a, job):
    name, level, seed = job
    os.makedirs(a.out, exist_ok=True)
    tag = os.path.join(a.out, 'tele-%s-%d' % (name, seed))
    with open(tag + '.pads', 'w') as f:
        f.write('\n'.join('%02X' % v for v in pads(a.title, seed, a.frames)) + '\n')
    env = dict(os.environ)
    env.update(run_env(a.title, level, seed, a.every))
    env['PS_POLL_REPLAY'] = tag + '.pads'
    env['NGP_PCS'] = tag + '.pcs'
    env['NGP_FLOW'] = tag + '.flow'
    if a.png:
        os.makedirs(tag + '.png', exist_ok=True)
        env['PS_PNG'] = tag + '.png:%d' % a.png
    r = subprocess.run([a.ref, a.rom, str(a.frames)], env=env, capture_output=True, text=True)
    return job, (r.stderr.strip().splitlines() or [''])[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('title')
    ap.add_argument('--rom', required=True)
    ap.add_argument('--ref', default=os.path.join(ROOT, 'build-ngpc', 'ngp_ref'))
    ap.add_argument('--levels', help='comma-separated level names (default: all)')
    ap.add_argument('--seeds', type=int, default=2)
    ap.add_argument('--first-seed', type=int, default=1)
    ap.add_argument('--frames', type=int, default=12000)
    ap.add_argument('--every', type=int, default=90)
    ap.add_argument('--jobs', type=int, default=2)
    ap.add_argument('--png', type=int, default=0, help='a picture every N frames (checking the runs by eye)')
    ap.add_argument('--out')
    ap.add_argument('--merge', action='store_true')
    a = ap.parse_args()
    a.out = a.out or os.path.join(ROOT, 'games', a.title, 'build', 'cover')
    lv = TITLES[a.title]['levels']
    names = a.levels.split(',') if a.levels else list(lv)
    jobs = [(n, lv[n], s) for n in names for s in range(a.first_seed, a.first_seed + a.seeds)]
    with ThreadPoolExecutor(a.jobs) as ex:
        for (n, level, seed), msg in ex.map(lambda j: run_one(a, j), jobs):
            print('%-5s seed %d: %s' % (n, seed, msg))
    if a.merge:
        cfg = os.path.join(ROOT, 'games', a.title, 'recomp.json')
        flows = [os.path.join(a.out, 'tele-%s-%d.flow' % (n, s)) for n, _, s in jobs]
        subprocess.run([sys.executable, os.path.join(HERE, 'ngp_seeds.py'), a.rom, cfg] + flows, check=True)


if __name__ == '__main__':
    main()
