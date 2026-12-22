#!/usr/bin/env python3
"""pair_compare.py TITLE RECORDING.polls [--disc DISC.cue --prefix PREFIX.polls] [--reads N] [--out DIR]:
does a game look and sound the same as its native port? One recording is replayed on the native port
(games/TITLE, sidebyside.json's "exe" and "rom") and on its counterpart - the original cartridge in the
reference player, or with --disc the compilation disc (booted with PREFIX: a disc session's reads up to that
game's launch, as session_split.py's .from gives) - and the two are compared read by read: both log the frame
of every pad read (PS_WATCH), so a load that takes a frame more on one side does not shift the comparison, and a
picture that matches the other side's one read earlier or later (the disc's load lag: its reads follow the disc,
not the native port) counts as identical, reported apart.

  picture  at every read: the share of pixels that differ (a wider native picture is cropped to the centre);
           the worst moments saved side by side (OUT/worst-*.png: counterpart | native | difference in red)
  sound    one-second windows (60 reads): loudness (RMS, dB) and spectrum (cosine similarity of the magnitude
           spectra) - the native synthesizer is not the emulator's sample for sample, so a window is flagged
           when its spectrum similarity is under 0.85 or its loudness differs by more than 6 dB

OUT/report.md sums it up. --reads N: the first N reads only (default 3600, a minute)."""
import json, os, subprocess, sys, tempfile, wave
import numpy as np
from PIL import Image, ImageChops

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
REF = os.path.join(ROOT, 'games/sh1/build-trace/genrecomp_build/genrecomp_ref')
RATE = 44100
FPS = 59.92


def run(cmd, env, cwd=None):
    subprocess.run(cmd, env={**os.environ, **env}, cwd=cwd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def watch(path, base=0):
    """read -> frame, from a PS_WATCH file (reads from base on, renumbered from 0)"""
    out = {}
    for l in open(path):
        f = l.split()
        if len(f) >= 2 and int(f[0]) >= base and int(f[0]) - base not in out: out[int(f[0]) - base] = int(f[1])
    return out


def wav(path):
    with wave.open(path) as w:
        a = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).reshape(-1, 2).astype(np.float32)
    return a.mean(axis=1) / 32768.0


def main():
    a = sys.argv[1:]; opt = {}
    for k in ('--disc', '--prefix', '--reads', '--out', '--ref-rom'):
        if k in a: i = a.index(k); opt[k] = a[i + 1]; del a[i:i + 2]
    title, rec = a[0], os.path.abspath(a[1])
    nreads = int(opt.get('--reads', 3600))
    out = os.path.abspath(opt.get('--out', tempfile.mkdtemp(prefix=f'pair-{title}-')))
    os.makedirs(out, exist_ok=True)
    gdir = os.path.join(ROOT, 'games', title)
    sbs = json.load(open(os.path.join(gdir, 'sidebyside.json')))
    exe = os.path.join(gdir, sbs.get('exe', 'build/' + title))
    rom = next(p for p in (os.path.join(ROOT, 'roms', sbs['rom']), os.path.join(ROOT, '..', 'roms', sbs['rom'])) if os.path.exists(p))
    lines = open(rec).readlines()[:nreads]
    piece = os.path.join(out, 'piece.polls'); open(piece, 'w').write(''.join(lines))
    frames = int(len(lines) * 2.2) + 600

    # the native port - or, --ref-rom ROM, that cartridge in the reference player (a game with no native port of its
    # own: SHBS, the SHK + SH1 lock-on, against its disc; games/shk1 is SHK1)
    nd = os.path.join(out, 'native'); os.makedirs(nd, exist_ok=True)
    if '--ref-rom' in opt:
        run([REF, '--headless', '--frames', str(frames), os.path.abspath(opt['--ref-rom'])], {'PS_POLL_REPLAY': piece,
            'PS_WATCH': nd + '/w.txt:F600', 'PS_FRAMES_DIR': nd, 'PS_FRAMES_EVERY': '1', 'PS_WAV_OUT': nd + '/a.wav'})
    else:
        run([exe, '--headless', '--frames', str(frames), rom], {'PS_POLL_REPLAY': piece, 'PS_WATCH': nd + '/w.txt:F600',
            'PS_FRAMES_DIR': nd, 'PS_WAV': nd + '/a.wav'}, cwd=gdir)
    # its counterpart: the cartridge, or the disc after the session's own reads up to the launch
    cd = os.path.join(out, 'counterpart'); os.makedirs(cd, exist_ok=True)
    base = 0
    if '--disc' in opt:
        pre = open(opt['--prefix']).readlines(); base = len(pre)
        both = os.path.join(out, 'both.polls'); open(both, 'w').write(''.join(pre + lines))
        run([REF, '--headless', '--frames', str(frames * 2 + 3000), opt['--disc']], {'GENRECOMP_REGION': '1',
            'PS_POLL_REPLAY': both, 'PS_WATCH': cd + '/w.txt:F600', 'PS_FRAMES_DIR': cd, 'PS_FRAMES_EVERY': '1',
            'PS_WAV_OUT': cd + '/a.wav'})
    else:
        run([REF, '--headless', '--frames', str(frames), rom], {'PS_POLL_REPLAY': piece, 'PS_WATCH': cd + '/w.txt:F600',
            'PS_FRAMES_DIR': cd, 'PS_FRAMES_EVERY': '1', 'PS_WAV_OUT': cd + '/a.wav'})
    wn, wc = watch(nd + '/w.txt'), watch(cd + '/w.txt', base)
    reads = [r for r in range(len(lines)) if r in wn and r in wc]
    if not reads: sys.exit('no common reads: did both runs start?')

    # picture, at every read
    def img(d, f):
        p = os.path.join(d, 'f%06d.png' % f)
        return Image.open(p).convert('RGB') if os.path.exists(p) else None
    def fit(ni, ci):
        if ni.width != ci.width:                                   # widescreen native: its centre
            x0 = (ni.width - ci.width) // 2; ni = ni.crop((x0, 0, x0 + ci.width, ci.height))
        return ni.resize(ci.size) if ni.height != ci.height else ni
    pic = []; lag = 0
    for r in reads:
        ci, ni = img(cd, wc[r]), img(nd, wn[r])
        if ci is None or ni is None: continue
        ni = fit(ni, ci)
        d = np.asarray(ImageChops.difference(ci, ni).convert('L')) > 0
        if d.any():                                                # load lag: the same picture one read off
            for q in (r - 1, r + 1):
                nq = img(nd, wn[q]) if q in wn else None
                if nq is not None and not ImageChops.difference(ci, fit(nq, ci)).getbbox():
                    d = np.zeros_like(d); lag += 1; break
        pic.append((r, float(d.mean()), ci, ni, d))
    bad = sorted((p for p in pic if p[1] > 0), key=lambda p: -p[1])
    for k, (r, share, ci, ni, d) in enumerate(bad[:5]):
        red = Image.new('RGB', ci.size, (255, 0, 0))
        di = Image.composite(red, ci.convert('L').convert('RGB'), Image.fromarray((d * 255).astype('uint8')))
        w = Image.new('RGB', (ci.width * 3 + 8, ci.height), (40, 40, 40))
        w.paste(ci, (0, 0)); w.paste(ni, (ci.width + 4, 0)); w.paste(di, (2 * ci.width + 8, 0))
        w.save(os.path.join(out, f'worst-{k + 1}-read{r}.png'))
    pic = [(p[0], p[1]) for p in pic]; bad = [(p[0], p[1]) for p in bad]   # free the pictures

    # sound, one-second windows aligned on the reads
    snd = []
    if os.path.exists(nd + '/a.wav') and os.path.exists(cd + '/a.wav'):
        an, ac = wav(nd + '/a.wav'), wav(cd + '/a.wav')
        c0 = wc[reads[0]]                                           # the counterpart's sound before the game (a disc's boot) is skipped
        for i in range(0, len(reads) - 60, 60):
            r0, r1 = reads[i], reads[i + 60]
            sn = an[int(wn[r0] * RATE / FPS):int(wn[r1] * RATE / FPS)]
            sc = ac[int(wc[r0] * RATE / FPS):int(wc[r1] * RATE / FPS)]
            n = min(len(sn), len(sc))
            if n < RATE // 4: continue
            sn, sc = sn[:n], sc[:n]
            rms = lambda s: 20 * np.log10(np.sqrt(np.mean(s * s)) + 1e-6)
            fn, fc = np.abs(np.fft.rfft(sn)), np.abs(np.fft.rfft(sc))
            k = len(fn) // 512 * 512 or len(fn)                    # coarse bands: tolerant to tiny pitch/phase
            bn, bc = fn[:k].reshape(-1, max(1, k // 512)).sum(1), fc[:k].reshape(-1, max(1, k // 512)).sum(1)
            sim = float(bn @ bc / (np.linalg.norm(bn) * np.linalg.norm(bc) + 1e-9))
            ln, lc = rms(sn), rms(sc)
            quiet = ln < -60 and lc < -60
            snd.append((r0, sim if not quiet else 1.0, ln, lc, (not quiet) and (sim < 0.85 or abs(ln - lc) > 6)))

    # report
    same = sum(1 for p in pic if p[1] == 0)
    rep = [f'# {title}: {"the cartridge" if "--ref-rom" in opt else "native port"} vs {"the compilation disc" if "--disc" in opt else "the original cartridge"}',
           '', f'Recording: `{os.path.relpath(rec, ROOT)}`, {len(lines)} reads, {len(reads)} compared.', '',
           f'**Picture:** {same}/{len(pic)} reads identical' + (f' ({lag} of them one read off: a load that took a frame more on one side)' if lag else '') + (f'; worst: read {bad[0][0]} ({bad[0][1]:.2%} of pixels)'
           if bad else ''), '']
    if bad:
        runs = []
        for r, sh in sorted(bad):
            if runs and r - runs[-1][1] <= 3: runs[-1][1] = r; runs[-1][2] = max(runs[-1][2], sh); runs[-1][3] += 1
            else: runs.append([r, r, sh, 1])
        rep += ['Where: ' + ', '.join(f'{a}-{b} ({n}, up to {m:.0%})' if a != b else f'{a} ({m:.0%})'
                                      for a, b, m, n in runs[:40]) + (' ...' if len(runs) > 40 else ''), '']
        rep += ['| read | pixels different |', '|---|---|'] + [f'| {r} | {s:.2%} |' for r, s in [(p[0], p[1]) for p in bad[:10]]] + ['']
    flagged = [s for s in snd if s[4]]
    rep += [f'**Sound:** {len(snd) - len(flagged)}/{len(snd)} one-second windows alike'
            + (f' (spectrum similarity ≥ 0.85, loudness within 6 dB)' if snd else ' (no sound captured)'), '']
    if flagged:
        rep += ['| from read | spectrum similarity | native dB | counterpart dB |', '|---|---|---|---|'] + \
               [f'| {r} | {s:.2f} | {a_:.1f} | {b_:.1f} |' for r, s, a_, b_, _ in flagged[:15]] + ['']
    open(os.path.join(out, 'report.md'), 'w').write('\n'.join(rep) + '\n')
    print('\n'.join(rep[:8])); print(f'(full report: {out}/report.md)')


if __name__ == '__main__':
    main()
