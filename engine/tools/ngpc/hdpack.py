#!/usr/bin/env python3
"""HD pack tooling for a Neo Geo Pocket Color port (the K2GE renderer's replacement characters, ngp_hd.c).

  dump   runs the game headless with NGP_HD_DUMP: the attract demo and each act's teleport coverage run (the same
         runs as k2ge_check.py) - every character + palette seen (tiles_<run>.txt: where, how often), each distinct
         sprite chain and each scroll plane showing new art, as 1x RGBA pictures with every character's place.
  build  the pack from the dump (ngp_hdpack): the assemblies upscaled algorithmically (--method xbr|epx|nearest,
         --scale 2-6, default xbr 4) and cut back into characters; installed where the game looks for it (the
         title's settings folder; DISPLAY > HD PACK: ON) unless --no-install.
         --ai realesrgan: OPT-IN ONLY - the assemblies go through Real-ESRGAN (realesrgan-ncnn-vulkan, which you
         install yourself; --ai-bin PATH, --ai-model NAME, default realesr-animevideov3) instead, 4x, then the same cut.
         Without that flag no AI model is ever used.

Everything goes to games/<title>/hd/ (git-ignored: the pictures are the game's art, never committed).

    python3 hdpack.py dump shp --rom roms/shp.ngc [--levels NSI1,NSI2] [--frames 12000] [--jobs 2]
    python3 hdpack.py build shp [--scale 4] [--method xbr] [--sheet] [--ai realesrgan]
"""
import argparse
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, HERE)
from ngp_teleport_cover import TITLES, run_env, pads


def dump(a, hd):
    exe = a.exe or os.path.join(ROOT, 'games', a.title, 'build', a.title)
    out = os.path.join(hd, 'dump')
    os.makedirs(out, exist_ok=True)
    lv = TITLES[a.title]['levels']
    names = a.levels.split(',') if a.levels else list(lv)
    runs = [('attract', None)] + [(n, lv[n]) for n in names]

    def one(run):
        name, level = run
        env = dict(os.environ)
        frames = a.attract
        if level is not None:
            env.update(run_env(a.title, level, a.seed, a.every))
            p = os.path.join(hd, 'pads-%s.txt' % name)
            with open(p, 'w') as f:
                f.write('\n'.join('%02X' % v for v in pads(a.title, a.seed, a.frames)) + '\n')
            env['PS_POLL_REPLAY'] = p
            frames = a.frames
        env['NGP_HD_DUMP'] = out
        env['NGP_HD_RUN'] = name
        r = subprocess.run([exe, '--headless', a.rom, str(frames)], env=env, capture_output=True, text=True)
        line = [l for l in r.stderr.splitlines() if l.startswith('ngp_hd:')]
        return name, line[-1] if line else r.stderr.strip()[-200:]

    with ThreadPoolExecutor(a.jobs) as ex:
        for name, msg in ex.map(one, runs):
            print('%-8s %s' % (name, msg))
    keys = set()
    for f in os.listdir(out):
        if f.startswith('tiles_'):
            keys |= {l.split()[0] for l in open(os.path.join(out, f)) if not l.startswith('#')}
    nspr = len([f for f in os.listdir(os.path.join(out, 'sprites')) if f.endswith('.png')])
    nch = len([f for f in os.listdir(os.path.join(out, 'chunks')) if f.endswith('.png')])
    print('dump: %d distinct characters+palettes, %d sprite pictures, %d plane pictures in %s' % (len(keys), nspr, nch, out))


def ai_upscale(a, src, dst):
    """Real-ESRGAN over every assembly picture (opt-in: only with --ai)."""
    exe = a.ai_bin or shutil.which('realesrgan-ncnn-vulkan')
    if not exe:
        sys.exit('hdpack: --ai realesrgan needs realesrgan-ncnn-vulkan (github.com/xinntao/Real-ESRGAN releases); '
                 'give its path with --ai-bin. Nothing was generated.')
    n = 0
    for sub in ('sprites', 'chunks'):
        os.makedirs(os.path.join(dst, sub), exist_ok=True)
        for f in sorted(os.listdir(os.path.join(src, sub))):
            if not f.endswith('.png'):
                continue
            o = os.path.join(dst, sub, f)
            if os.path.exists(o):
                continue
            subprocess.run([exe, '-i', os.path.join(src, sub, f), '-o', o, '-s', '4', '-n', a.ai_model],
                           check=True, capture_output=True)
            n += 1
    print('hdpack: Real-ESRGAN (%s) upscaled %d pictures into %s' % (a.ai_model, n, dst))


def build(a, hd):
    tool = a.tool or os.path.join(ROOT, 'games', a.title, 'build', 'ngpc_build', 'ngp_hdpack')
    src = os.path.join(hd, 'dump')
    out = os.path.join(hd, 'hdpack-ai.bin' if a.ai else 'hdpack.bin')
    cmd = [tool, src, out, '--scale', str(a.scale), '--method', a.method]
    if a.ai:
        if a.ai != 'realesrgan':
            sys.exit('hdpack: --ai: only realesrgan is supported')
        up = os.path.join(hd, 'ai-' + a.ai_model)
        ai_upscale(a, src, up)
        cmd += ['--upscaled', up]
    if a.sheet:
        cmd += ['--sheet', os.path.join(hd, 'sheet%s.png' % ('-ai' if a.ai else ''))]
    subprocess.run(cmd, check=True)
    if not a.no_install:
        dst = os.path.join(os.path.expanduser('~'), 'Library', 'Application Support', 'PixelSorcery', a.title)
        os.makedirs(dst, exist_ok=True)
        shutil.copy(out, os.path.join(dst, 'hdpack.bin'))
        print('hdpack: installed as %s (DISPLAY > HD PACK: ON)' % os.path.join(dst, 'hdpack.bin'))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cmd', choices=['dump', 'build'])
    ap.add_argument('title')
    ap.add_argument('--rom')
    ap.add_argument('--exe')
    ap.add_argument('--tool')
    ap.add_argument('--levels')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--frames', type=int, default=12000)
    ap.add_argument('--attract', type=int, default=6000)
    ap.add_argument('--every', type=int, default=90)
    ap.add_argument('--jobs', type=int, default=2)
    ap.add_argument('--scale', type=int, default=4)
    ap.add_argument('--method', default='xbr', choices=['xbr', 'epx', 'nearest'])
    ap.add_argument('--sheet', action='store_true')
    ap.add_argument('--no-install', action='store_true')
    ap.add_argument('--ai', help='OPT-IN: realesrgan (AI super-resolution; off unless given)')
    ap.add_argument('--ai-bin')
    ap.add_argument('--ai-model', default='realesr-animevideov3')
    a = ap.parse_args()
    hd = os.path.join(ROOT, 'games', a.title, 'hd')
    os.makedirs(hd, exist_ok=True)
    if a.cmd == 'dump':
        if not a.rom:
            sys.exit('hdpack dump: --rom is needed')
        dump(a, hd)
    else:
        build(a, hd)


if __name__ == '__main__':
    main()
