#!/usr/bin/env python3
"""Find the player's and the camera's position words in NGPC RAM (dump-and-correlate), for teleport coverage.

Takes the RAM dumps of a recorded play (PS_RAM_DUMP=dir:EVERY on ngp_ref or the port: dir/ram_<poll>.bin, RAM
$4000-$7FFF) over polls where the player runs through a level, and lists 16-bit little-endian words that move
like a horizontal / vertical position (a smooth walk with a large range), then pairs (player, camera) whose
difference stays within the 160x152 screen - the camera follows the player. Confirm a pair by teleporting
(PS_TELEPORT, ngp_poll.c) and looking at the picture.

    python3 find_camera_ngpc.py dumpdir FROM TO
"""
import glob
import os
import re
import struct
import sys


def main():
    d, lo, hi = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
    files = []
    for p in glob.glob(os.path.join(d, 'ram_*.bin')):
        n = int(re.search(r'ram_(\d+)', p).group(1))
        if lo <= n <= hi:
            files.append((n, p))
    files.sort()
    rams = [open(p, 'rb').read() for _, p in files]
    N = len(rams)
    series = {}
    for off in range(0, 0x4000 - 1):
        s = [struct.unpack_from('<H', r, off)[0] for r in rams]
        rng = max(s) - min(s)
        if rng < 64 or rng > 0x4000:
            continue
        steps = [s[i + 1] - s[i] for i in range(N - 1)]
        big = sum(1 for x in steps if abs(x) > 24)
        if big > N * 0.02:
            continue
        moving = sum(1 for x in steps if x != 0)
        if moving < N * 0.2:
            continue
        series[0x4000 + off] = s
    print('%d position-like words over %d dumps (polls %d-%d)' % (len(series), N, files[0][0], files[-1][0]))
    for a, s in sorted(series.items(), key=lambda kv: -(max(kv[1]) - min(kv[1])))[:30]:
        print('  %04X range %5d first %5d last %5d' % (a, max(s) - min(s), s[0], s[-1]))
    print('pairs (player, camera) - difference within the screen, camera moving with the player:')
    out = []
    keys = sorted(series)
    for a in keys:
        for b in keys:
            if a == b:
                continue
            sa, sb = series[a], series[b]
            diff = [x - y for x, y in zip(sa, sb)]
            if min(diff) < 0 or max(diff) > 160:
                continue
            ra = max(sa) - min(sa)
            if ra < 128:
                continue
            out.append((ra, a, b, min(diff), max(diff)))
    for ra, a, b, mn, mx in sorted(out, reverse=True)[:30]:
        print('  player %04X camera %04X  range %d  player-camera %d..%d' % (a, b, ra, mn, mx))


if __name__ == '__main__':
    main()
