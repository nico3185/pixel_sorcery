#!/usr/bin/env python3
"""extra_drivers.py ROM driver.json OUT.c: a cartridge's other Z80 drivers, appended to the title's z80_driver.c.

driver.json "extra": [{"name": ..., "uploads": [...], "code": [...]}, ...] - each one a driver the 68K
uploads later (the DC Collection: its menu runs QS's driver, choosing COI
uploads COI's), described as the main driver is (build_image.py's uploads, the code ranges).
Each is recompiled (z80recomp.py --name extraK) into OUT.c, followed by ps_z80_game_drivers: it
registers the main driver and these with ps_audio_add_driver; at each /RESET release the engine runs
the one whose code bytes are in Z80 RAM. Nothing is written without "extra".
"""
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    rom_path, cfg_path, out = sys.argv[1:4]
    extra = json.load(open(cfg_path)).get('extra', [])
    if not extra:
        return
    rom = open(rom_path, 'rb').read()
    with open(out, 'a') as w:
        w.write('\n/* the cartridge\'s other drivers (audio/driver.json "extra", tools/z80recomp/extra_drivers.py) */\n')
        w.write('void ps_audio_add_driver(void (*run)(PsZ80 *), const unsigned char *image, unsigned len);\n')
    for k, d in enumerate(extra):
        img = bytearray(0x2000)
        for u in d['uploads']:
            r, z, n = (int(u[f], 0) for f in ('rom', 'z80', 'len'))
            img[z:z + n] = rom[r:r + n]
        end = max(int(c.split('-')[1], 0) for c in d['code']) + 1
        with tempfile.TemporaryDirectory() as t:
            ip, cp = os.path.join(t, 'z80.bin'), os.path.join(t, 'z80.c')
            open(ip, 'wb').write(img)
            codes = [a for c in d['code'] for a in ('--code', c)]
            subprocess.run([sys.executable, os.path.join(HERE, 'z80recomp.py'), '--image', ip, *codes,
                            '--name', f'extra{k}', '-o', cp], check=True, stdout=subprocess.DEVNULL)
            body = open(cp).read()
        with open(out, 'a') as w:
            w.write(f'\n/* extra driver {k}: {d.get("name", "")} */\n')
            # the main file's #include lines are already there
            w.write('\n'.join(l for l in body.splitlines() if not l.startswith('#include')) + '\n')
            w.write(f'static const unsigned char s_extra{k}_image[{end}] = {{{",".join(str(b) for b in img[:end])}}};\n')
        print(f'extra driver {k} ({d.get("name", "")}): code $0000-${end - 1:04X}', file=sys.stderr)
    with open(out, 'a') as w:
        w.write('static void s_register_drivers(void)\n{\n')
        w.write('    ps_audio_add_driver(ps_z80_game_run, ps_z80_game_image_data, sizeof ps_z80_game_image_data);\n')
        for k in range(len(extra)):
            w.write(f'    ps_audio_add_driver(ps_z80_extra{k}_run, s_extra{k}_image, sizeof s_extra{k}_image);\n')
        w.write('}\nvoid (*ps_z80_game_drivers)(void) = s_register_drivers;\n')


if __name__ == '__main__':
    main()
