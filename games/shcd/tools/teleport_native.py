#!/usr/bin/env python3
"""teleport_native.py DISC.cue [--seeds 1,2] [--jobs 2] [--out DIR]: SHCD's code far along each stage, on the
native build - the Mega Drive's teleport_cover.py for the disc.

Each run replays a stage-select entry's start (build/native_starts/stageK.polls, native_starts.sh), then 60 s of
scripted play (teleport_cover.play) while PS_TELEPORT puts Sonic and the camera at a random spot of the act every 240
game frames. SHCD's RAM is SH1's for the player ($D008/$D00C) and the camera ($F700/$F704, limits $F72A/
$F72E); it keeps no game mode at $F600, so "in a stage" is Sonic's object at $D000 (ID 01), the game-frame clock the
main loop's counter at $FF1504, the lives $FF1508 (refilled: no game over mid-run). Per run: the missed entries
(PS_OVERLAY_LOG "overlay miss PROGRAM $ADDR" - append them to tools/seeds_REGION.tsv and regenerate) and the
interpreter's cover (PS_INTERP_COVER). Env PS_JOBS overrides --jobs.
"""
import argparse, glob, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

G = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(G))
sys.path.insert(0, os.path.join(ROOT, 'engine', 'tools'))
import teleport_cover as tc

TELE = 'D008,D00C,F700,F704,F72A,F72E,c,240,{seed},0'
ENV = {'PS_TELE_MODE': 'D000=01', 'PS_TELE_CLOCK': '1504', 'PS_TELE_LIVES': '1508=03', 'PS_OVERLAY_LOG': '1'}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cue')
    ap.add_argument('--seeds', default='1,2')
    ap.add_argument('--jobs', type=int, default=int(os.environ.get('PS_JOBS', 2)))
    ap.add_argument('--secs', type=int, default=60)
    ap.add_argument('--out', default=os.path.join(G, 'build', 'teleport'))
    a = ap.parse_args()
    exe = os.path.join(G, 'build', 'shcd_native')
    os.makedirs(a.out, exist_ok=True)
    starts = sorted(glob.glob(os.path.join(G, 'build', 'native_starts', 'stage*.polls')),
                    key=lambda p: int(os.path.basename(p)[5:-6]))
    if not starts: sys.exit('no build/native_starts/stage*.polls: run tools/native_starts.sh first')

    def run(job):
        p, sd = job; k = int(os.path.basename(p)[5:-6]); base = os.path.join(a.out, f's{k}-{sd}')
        st = open(p).read().splitlines(); n = len(st) + a.secs * 60
        open(base + '.polls', 'w').write('\n'.join(st + tc.play(sd * 1000 + k, a.secs * 60)) + '\n')
        env = {**os.environ, **ENV, 'PS_TELEPORT': TELE.format(seed=sd * 977 + k), 'PS_POLL_REPLAY': base + '.polls',
               'PS_POLL_STOP': str(n - 1), 'PS_INTERP_COVER': base + '.icov'}
        r = subprocess.run([exe, '--headless', '--frames', str(n * 3), a.cue], env=env, capture_output=True, text=True,
                           timeout=3000)
        miss = sorted({l for l in r.stderr.splitlines() if l.startswith('overlay miss')})
        open(base + '.miss', 'w').write(''.join(l + '\n' for l in miss))
        ic = open(base + '.icov', 'rb').read() if os.path.exists(base + '.icov') else b''
        pcs = ['$%06X' % ((i * 8 + b) * 2) for i, x in enumerate(ic) for b in range(8) if x >> b & 1]
        return k, sd, miss, pcs

    jobs = [(p, int(s)) for p in starts for s in a.seeds.split(',')]
    allmiss, allpcs = set(), set()
    with ThreadPoolExecutor(a.jobs) as ex:
        for k, sd, miss, pcs in ex.map(run, jobs):
            allmiss.update(miss); allpcs.update(pcs)
            print(f'stage {k} seed {sd}: {len(miss)} missed entries, {len(pcs)} instructions interpreted'
                  + (f' {pcs[:4]}' if pcs else ''), flush=True)
    print(f'{len(jobs)} runs: {len(allmiss)} missed entries, {len(allpcs)} instructions interpreted; misses in {a.out}/*.miss')


if __name__ == '__main__':
    main()
