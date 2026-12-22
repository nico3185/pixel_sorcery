#!/usr/bin/env python3
"""Master System self-check: the recompiled port against the reference at every poll (frame), on the same pads.

Runs the reference player (sms_ref) and the port (<title>_oracle) with PS_CHECKPOINTS (32 hashes of the 256-byte
blocks of RAM $C000-$DFFF per poll) and compares: MATCH when every poll's RAM is equal, else the first poll and
the RAM blocks that differ (with both RAM images at that poll, PS_RAM_DUMP, when --dump is given).

    python3 selfcheck.py --ref games/shc-sms/build/sms_build/sms_ref --port games/shc-sms/build/shc-sms_oracle \\
        --rom roms/shc-sms-sms.sms --frames 3255 [--pads games/shc-sms/pads/level1.txt] [--mask C000-C010]

--pads: a pad script (pads.py: N:HH tokens) or a recorded .polls file.
"""
import argparse
import os
import subprocess
import sys
import tempfile


def run(exe, rom, frames, env_extra, out_ck, log):
    env = dict(os.environ)
    env.update(env_extra)
    env['PS_CHECKPOINTS'] = out_ck
    r = subprocess.run([exe, rom, str(frames)], env=env, capture_output=True, text=True)
    with open(log, 'w') as f:
        f.write(r.stdout + r.stderr)
    return r.returncode, r.stderr


def load(ck):
    out = []
    for line in open(ck):
        p = line.split()
        out.append((int(p[0]), p[1:]))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ref', required=True)
    ap.add_argument('--port', required=True)
    ap.add_argument('--rom', required=True)
    ap.add_argument('--frames', type=int, default=3000)
    ap.add_argument('--pads')
    ap.add_argument('--mask')
    ap.add_argument('--out')
    ap.add_argument('--env', action='append', default=[], help='extra VAR=value for both sides (PS_TELEPORT...)')
    a = ap.parse_args()
    out = a.out or tempfile.mkdtemp(prefix='sms_selfcheck_')
    os.makedirs(out, exist_ok=True)
    env = {}
    if a.pads:
        pads = os.path.abspath(a.pads)
        if pads.endswith('.txt'):                      # a script: expanded to one pad byte per poll
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            import pads as P
            pads = os.path.join(out, 'pads.polls')
            open(pads, 'w').write('\n'.join(P.expand(a.pads)) + '\n')
        env['PS_POLL_REPLAY'] = pads
    if a.mask:
        env['PS_CHECKPOINT_MASK'] = a.mask
    for kv in a.env:
        k, v = kv.split('=', 1)
        env[k] = v
    rc1, e1 = run(a.ref, a.rom, a.frames, env, os.path.join(out, 'ref.ck'), os.path.join(out, 'ref.log'))
    rc2, e2 = run(a.port, a.rom, a.frames, env, os.path.join(out, 'port.ck'), os.path.join(out, 'port.log'))
    sys.stderr.write(e2)
    r = load(os.path.join(out, 'ref.ck'))
    p = load(os.path.join(out, 'port.ck'))
    n = min(len(r), len(p))
    for i in range(n):
        if r[i][1] != p[i][1]:
            blocks = [b for b in range(32) if r[i][1][b] != p[i][1][b]]
            print('DIVERGE at poll %d (of %d): RAM blocks %s' % (r[i][0], n,
                  ' '.join('%04X' % (0xC000 + b * 256) for b in blocks)))
            return 1
    if len(r) != len(p):
        print('MATCH on %d polls, but the sides ran %d and %d polls (port rc %d)' % (n, len(r), len(p), rc2))
        return 1
    print('MATCH at all %d polls' % n)
    return 0


if __name__ == '__main__':
    sys.exit(main())
