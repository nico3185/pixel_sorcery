#!/usr/bin/env python3
"""disc_triage.py GAME RECORDING.polls [OUT.md]: why a game's own disc parts from its cartridge on a recording - the
studies that found this branch's faults, as one report:
  1. does the disc follow (disc_vs_cart), and where it parts
  2. the VBlank counter ($FFFE0C) and random seed ($FFF636) disc vs cartridge, read by read: where they drift (a lag
     frame one side has: VBlank margin, a DMA spilling into the display)
  3. the first RAM difference before the parting, relocated pointers left out (the disc images' maps): bisection over
     the object slots, then every byte at that read - the object, palette or table to trace next
GAME: sh1, sh2, sh3, shk, shbs. The disc is build/megacd/GAME/GAME.cue (game_disc.sh), the boot
prefix build/megacd/scoreboard/pre_boot.polls (disc_scoreboard.sh). A .poke beside the recording is applied."""
import glob, os, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import disc_vs_cart as dvc, state_compare as sc

ROOT = dvc.ROOT
ROMS = {'sh1': 'sh1.bin', 'sh2': 'sh2.bin', 'sh3': 'sh3.bin', 'shk': 'shk.bin',
        'shbs': 'shk_sh1.bin', 'sh3k': 'sh3k.bin'}
OBJ = {'sh1': (0xD000, 0x40), 'sh2': (0xB000, 0x40)}            # object RAM base, slot size (else SH3's)


def maps(g):
    rg = []
    for f in glob.glob(os.path.join(ROOT, 'build/megacd', g, 'work/**/*.map'), recursive=True) + \
             glob.glob(os.path.join(ROOT, 'build/megacd', g, 'work/**/map_*.txt'), recursive=True):
        for x in open(f).read().replace('\n', ',').split(','):
            if '=' in x:
                a, b = x.split('=')[0].split('-'); rg.append((int(a, 16), int(b, 16), int(x.split('=')[1], 16)))
    return rg


# counters that only follow timing (step 2 shows them): the VBlank count, SH3 / SHK's lag-frame count
TIMING = set(range(0xFE0C, 0xFE10)) | {0xF628, 0xF629}


def diffs(cs, ds, rg, lo=0, hi=0xFC00):
    """bytes that differ, a long moved by the maps and the timing counters left out"""
    mv = lambda cv, dv: any(a <= cv < b and n + cv - a == dv for a, b, n in rg)
    out, x = [], lo
    while x < hi:
        if cs[x] == ds[x] or 0xFB00 <= x < 0xFC00 or x in TIMING: x += 1; continue
        ok = False
        for s in range(max(0, (x - 2) & ~1), x + 1, 2):
            if mv(int.from_bytes(cs[s:s + 4], 'big') & 0xFFFFFF, int.from_bytes(ds[s:s + 4], 'big') & 0xFFFFFF):
                ok = True; x = s + 4; break
        if not ok: out.append(x); x += 1
    return out


def main():
    a = sys.argv[1:]
    if len(a) < 2: sys.exit(__doc__)
    g, rec = a[0], os.path.abspath(a[1]); out = a[2] if len(a) > 2 else None
    rom = next(p for p in (os.path.join(ROOT, 'roms', ROMS[g]), os.path.join(ROOT, '..', 'roms', ROMS[g])) if os.path.exists(p))
    cue = os.path.join(ROOT, 'build/megacd', g, g + '.cue')
    pre = open(os.path.join(ROOT, 'build/megacd/scoreboard/pre_boot.polls')).readlines()
    lines = open(rec).readlines()
    pk = rec[:-6] + '.poke'
    if os.path.exists(pk): dvc.POKE = os.environ['GENRECOMP_POKE'] = open(pk).read().strip()
    rep = [f'# {g}: {os.path.basename(rec)}', '']

    # 1. follows?
    cl, fixes, r, c, dd, m = dvc.check(cue, pre, rom, lines)
    part = None if r is None else r
    rep += [f'**Follows:** {"to the end" if r is None else f"no - parts at read {r}"} ({len(lines)} reads)', '']

    # 2. counter and seed drift
    def w(target, ls, region):
        t = tempfile.mkdtemp(prefix='tr'); f = os.path.join(t, 'w.txt'); p = os.path.join(t, 'p.polls')
        open(p, 'w').write(''.join(ls))
        env = {**os.environ, 'PS_POLL_REPLAY': p, 'PS_WATCH': f + ':F600,FE0C+4,F636+4'}
        if region: env['GENRECOMP_REGION'] = '1'
        subprocess.run([dvc.runner(target, region, env), '--headless', '--frames', str(len(ls) * 2 + 900), target], env=env,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        o = {}
        for l in open(f) if os.path.exists(f) else []:
            x = l.split()
            if len(x) >= 5 and int(x[0]) not in o: o[int(x[0])] = (int(x[1]), x[2], int(x[3], 16), x[4])
        return o
    upto = (part or len(lines)) + 5
    wc = w(rom, lines[:upto], False); wd = {k - len(pre): v for k, v in w(cue, pre + lines[:upto], True).items() if k >= len(pre)}
    drift, prev = [], None
    for k in sorted(wc):
        if k not in wd: continue
        dc = wd[k][2] - wc[k][2]; seed = wc[k][3] == wd[k][3]
        if (dc, seed) != prev: drift.append((k, wc[k][1], dc, seed, wc[k][0], wd[k][0])); prev = (dc, seed)
    rep += ['**VBlank counter, disc minus cartridge** (a change = a lag frame on one side; "seed" = $FFF636 alike):', '',
            '| read | mode | disc - cart | seed alike | cart frame | disc frame |', '|---|---|---|---|---|---|']
    rep += [f'| {k} | {mo} | {dc:+d} | {"yes" if s else "no"} | {fc} | {fd} |' for k, mo, dc, s, fc, fd in drift[:20]] + ['']

    # 3. first RAM difference before the parting
    if part:
        rg = maps(g); base, slot = OBJ.get(g, (0xB000, 0x4A))
        def st(k):
            return sc.state(rom, lines, k, False), sc.state(cue, pre + lines, len(pre) + k, True)
        lo, hi = max(0, part - 2000), part
        while hi - lo > 1:
            mid = (lo + hi) // 2; cs, ds = st(mid)
            if cs and ds and diffs(cs, ds, rg, 0x0000, 0xFC00): hi = mid
            else: lo = mid
        cs, ds = st(hi); d = diffs(cs, ds, rg) if cs and ds else []
        rep += [f'**First RAM difference:** read {hi} ({len(d)} bytes)', '']
        for x in d[:24]:
            where = f' (object slot {(x - base) // slot:02X} +{(x - base) % slot:02X})' if base <= x < base + 0x2600 else ''
            rep.append(f'- $FF{x:04X}{where}: cartridge {cs[x]:02X}, disc {ds[x]:02X}')
    text = '\n'.join(rep) + '\n'
    if out: open(out, 'w').write(text)
    print(text)


if __name__ == '__main__':
    main()
