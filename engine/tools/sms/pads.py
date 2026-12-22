#!/usr/bin/env python3
"""pads.py SPEC.txt [-o OUT.polls]: a scripted pad sequence for the Master System tools (sms_ref, the port).

SPEC: tokens N:HH (N polls of pad byte HH, hex: 01 up 02 down 04 left 08 right 10 button 1 20 button 2
80 pause), '#' starts a comment. Writes one pad byte per line (PS_POLL_REPLAY), to stdout without -o."""
import sys


def expand(path):
    out = []
    for line in open(path):
        for tok in line.split('#', 1)[0].split():
            n, _, v = tok.partition(':')
            out += [f'{int(v, 16):02X}'] * int(n)
    return out


if __name__ == '__main__':
    a = sys.argv[1:]
    o = None
    if '-o' in a:
        i = a.index('-o'); o = a[i + 1]; del a[i:i + 2]
    text = '\n'.join(expand(a[0])) + '\n'
    (open(o, 'w') if o else sys.stdout).write(text)
