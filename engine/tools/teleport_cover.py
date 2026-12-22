#!/usr/bin/env python3
"""teleport_cover.py GAME [--runs N] [--secs S] [--every F] [--jobs J] [--levels A,B]: raise a Sonic game's instruction
coverage (kpi.py KPI A) by playing every level itself, with Sonic teleported around the act.

Each run replays a level's start (games/GAME/recordings/start-LEVEL.polls, with its .poke for SHK's RAM starts), then
S seconds of scripted play (running right, jumps, a few turns and crouches: pseudo-random from the run's seed) on the
GPGX tracer, while PS_TELEPORT (ps_poll.c, keyed by poll) puts Sonic and the camera at a random spot of the act every F frames -
objects, events and bosses far along it run. A run's PS_PCCOVER bitmap is kept as games/GAME/build/cover/
teleport-LEVEL-SEED.bin only when it executed instructions no kept bitmap had (kpi.py counts it at once). The runs'
polls stay in build/coverage/teleport/GAME/ (PS_TELEPORT with the same seed replays them on the tracer, the native port and a disc alike).
"""
import argparse, glob, os, random, shutil, subprocess, sys, zlib
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
ROMS = os.environ.get('PS_ROMS', os.path.join(ROOT, '..', 'roms'))
# player x, y; camera x, y; the act's extent (c: camera limits, l: layout size in 128-px blocks)
TELE = {'sh1': 'D008,D00C,F700,F704,F72A,F72E,c', 'sh2': 'B008,B00C,EE00,EE04,EECA,EECE,c',
        'sh3': 'B010,B014,EE78,EE7C,8000,8004,l', 'shk': 'B010,B014,EE78,EE7C,8000,8004,l',
        'sh3k': 'B010,B014,EE78,EE7C,8000,8004,l',
        'shk1': 'D008,D00C,F700,F704,F72A,F72E,c', 'shk2': 'B008,B00C,EE00,EE04,EECA,EECE,c'}
# the Disney games (their RAM found on the native port: words that follow the camera along a recorded play, then
# checked by teleporting - the player object, x and y words, as COI's $DC00): PS_TELEPORT's spec, ps_poll.c's
# PS_TELE_* (in a level, a game-frame clock, lives), and the watched word that says "in a level" (entry)
DISNEY = {'coi': ('DC10,DC14,FA84,FA80,FAA6,FAA4,c',
                                 {'PS_TELE_MODE': 'F300=000E', 'PS_TELE_CLOCK': 'F306', 'PS_TELE_LIVES': 'F325=03'}, ('F300+2', '000E')),
          'qs': ('A2D0,A2D4,852C,8528,8500,8508,c',
                        {'PS_TELE_MODE': 'FF18=0005', 'PS_TELE_CLOCK': '8F2A', 'PS_TELE_LIVES': 'none'}, ('FF18+2', '0005')),
          'woi': ('A010,A014,8520,8548,852C,8554,c',
                                {'PS_TELE_MODE': 'FFD0=0003', 'PS_TELE_CLOCK': 'FC92', 'PS_TELE_LIVES': 'none'}, ('FFD0+2', '0003'))}
TELE.update({g: v[0] for g, v in DISNEY.items()})
# the level drawer's copy of the camera, rounded (Camera_X/Y_pos_rounded, skdisasm's RAM map): moved with each hop
# (PS_TELEPORT's XR,YR) - left behind, SH3's drawer took a hop for scrolling and ran past its buffers (a fault)
# then LIM, the game's own camera limits (Camera_min_X_pos $EE14: min X, max X, min Y, max Y): hops inside them only -
# past them Angel Island 1's background deformation overran its line table into the VBlank routine byte (a fault)
ROUND = {'sh3': 'EE88,EE8A,EE14', 'shk': 'EE88,EE8A,EE14', 'sh3k': 'EE88,EE8A,EE14'}
# the object and ring managers read the act's placement lists incrementally from the camera: after a hop their
# cursors point at the old area (objects spawned from wrong entries, faults). Their routine bytes cleared
# (Object_load_routine $F76C, Rings_manager_routine $F710: the game's own reload, as HCZ1BGE_DoTransition does)
# make them start over at the new camera. Written with each hop (PS_TELE_SET).
RELOAD = {'sh3': 'F76C=00,F710=00', 'shk': 'F76C=00,F710=00', 'sh3k': 'F76C=00,F710=00'}


def tele_set(game, pl):
    return ','.join(x for x in ((pl[1] if pl else ''), RELOAD.get(game, '')) if x)
GAME = ''
N = 0x400000 // 16
# --plan: a game state from the disassemblies' RAM maps (sonicretro s1disasm/s2disasm/skdisasm) and the walkthroughs'
# rules, checked against each ROM's own code (games/G/disasm/listing.asm): (pokes at the level's load - the character,
# Player_mode/Player_option -, PS_TELE_SET written at each teleport). Its runs double-jump (Super Sonic, shield
# moves, Knuckles' glide, Tails' flight) and are kept apart: LEVEL-PLAN-i.
LOAD = 'FFF600=8C00:'
S3E = {'super': ('', 'FFB0=07,FE20=0032'),                 # 7 Chaos emeralds + 50 rings: Super on a double jump
       'knux': (f'{LOAD}FFFF08=0003;{LOAD}FFFF0A=0003', ''), # Knuckles alone (Player_mode 3): his own routes, bosses
       'tails': (f'{LOAD}FFFF08=0002;{LOAD}FFFF0A=0002', ''),
       'fire': ('', 'B02B=11'), 'ltng': ('', 'B02B=21'), 'bubl': ('', 'B02B=41')}   # status_secondary shield bits
# a shield as its monitor gives it (each ROM's monitor code, Monitor_Give_*_Shield): the status bits AND its object -
# Obj_*Shield's code at the Shield slot ($CCE8, a long) and Sonic as its parent ($CD2A). The bits alone left the
# previous shield object there, its frames read from the new shield's mappings: an odd address, a fault.
def shields(fire, ltng, bubl):
    obj = lambda a: f'CCE8={a >> 16:04X},CCEA={a & 0xFFFF:04X},CD2A=B000'
    return {'fire': ('', 'B02B=11,' + obj(fire)), 'ltng': ('', 'B02B=21,' + obj(ltng)), 'bubl': ('', 'B02B=41,' + obj(bubl))}


PLANS = {'sh1': {'rings': ('', 'FE20=0032')},           # 50 rings at the act's end: the giant ring, the special stage
         'sh2': {'super': ('', 'FFB1=07,FE20=0032'),    # Emerald_count, Ring_count (50: the star posts' stars too)
                    'tails': (f'{LOAD}FF70=0002;{LOAD}FF72=0002', ''),
                    # two-player split screen (Two_player_mode $FFD8) on its three zones: the results screen ($18) after
                    '2p': (f'{LOAD}FFFFD8=0001', '', ('EHZ1', 'EHZ2', 'MCZ1', 'MCZ2', 'CNZ1', 'CNZ2'))},
         'sh3': {**S3E, **shields(0x1815A, 0x18268, 0x18458), 'super': ('', 'FFB0=0007,FE20=0032')},   # SH3 alone: the count is a word
         'shk': {k: v for k, v in {**S3E, **shields(0x195A6, 0x196C2, 0x198BE)}.items() if k in ('super', 'knux', 'fire', 'ltng', 'bubl')},
         'sh3k': {**S3E, **shields(0x195A6, 0x196C2, 0x198BE), 'hyper': ('', 'FFB0=0707,FFB2=0303,FFB4=0303,FFB6=0303,FFB8=03,FE20=0032'),
                     # Competition mode (Competition_mode $FFE8, tested 57 times) on its five zones
                     'comp': (f'{LOAD}FFFFE8=0001', '', ('ALZ', 'BPZ', 'DPZ', 'CGZ', 'EMZ'))}}
# zones no recorded start reaches, started from another level's start with the zone poked at its load (probed: these
# load and hold game mode $0C; $1600/$1700 fall back to the title). SH3K: the five competition zones, the three bonus
# stages (they end back in Angel Island, as a bonus stage does), Lava Reef's boss act and Hidden Palace ($1601, $1701)
ZONES = {'sh3k': ('AIZ1', {'ALZ': '0E00', 'BPZ': '0F00', 'DPZ': '1000', 'CGZ': '1100', 'EMZ': '1200', 'BGUM': '1300',
                             'BPAC': '1400', 'BSLT': '1500', 'Z1601': '1601', 'Z1701': '1701'}),
         'shk': ('MHZ1', {'Z1601': '1601', 'Z1701': '1701'})}
# SH3K's Competition mode entered as a player does - the title menu's COMPETITION (Down, Start at the level-select
# recipe's timing), Grand Prix, the character select: the game sets Competition_mode ($FFE8) and its two-player state
# itself (setting the flag alone added 33 instructions); the zone poked at its load
def comp_polls():
    z = '0000 0000'; l = [z] * 500 + ['0002 0000'] * 3 + [z] * 97 + ['0080 0000'] * 4
    for _ in range(20): l += [z] * 56 + ['0080 0080'] * 4
    return l
MENUS = {'sh3k': (comp_polls, {'CALZ': '0E00', 'CBPZ': '0F00', 'CDPZ': '1000', 'CCGZ': '1100', 'CEMZ': '1200'})}
PLANS['shk1'] = PLANS['sh1']; PLANS['shk2'] = {'super': PLANS['sh2']['super']}


def bits(path):
    b = open(path, 'rb').read()
    return int.from_bytes(b[:N].ljust(N, b'\0'), 'little')


def entry(tr, rom, p, work):
    """the poll where a level start's act is first running (game mode $0C) + 60: the start is cut there - SH3's
    starts go on running right for 10000 polls, lose three lives and are back on the title by their end"""
    lv = os.path.basename(p)[6:-6]; c = os.path.join(work, lv + '.entry')
    if os.path.exists(c): return int(open(c).read())
    w = os.path.join(work, lv + '.watch')
    dw = DISNEY.get(GAME, (None, {}, ('F600', '0C')))[2]          # the "in a level" word and value
    env = {**os.environ, 'PS_POLL_REPLAY': p, 'PS_WATCH': w + f':{dw[0]},FE10+2'}
    if os.path.exists(p[:-6] + '.poke'): env['GENRECOMP_POKE'] = open(p[:-6] + '.poke').read().strip()
    n = sum(1 for _ in open(p))
    subprocess.run([os.path.dirname(tr) + '/genrecomp_trace', '--headless', '--frames', str(n * 2 + 600), '--trace-out',
                    '/dev/null', rom], env={**env, 'PS_POLL_STOP': str(n - 1)}, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, timeout=3600)
    e = None
    for l in open(w) if os.path.exists(w) else []:
        f = l.split()
        if len(f) >= 4 and f[2] == dw[1]: e = int(f[0]); break
    e = min(n, e + 60) if e is not None else n
    open(c, 'w').write(f'{e}\n'); return e


def play(seed, n, dj=False):
    """n polls of scripted play: right with jumps, now and then left, a crouch-spin or a pause in the pads (dj: and
    double jumps - a second press in the air, held a while: Super, a shield's move, a glide, a flight)"""
    r = random.Random(seed); out = []
    while len(out) < n:
        k = r.random()
        if dj and r.random() < 0.3: out += ['0028'] * 8 + ['0008'] * 4 + ['0028'] * r.randint(6, 60); continue
        if k < 0.55: out += ['0008'] * r.randint(10, 60) + ['0028'] * r.randint(4, 20)
        elif k < 0.70: out += ['0004'] * r.randint(20, 90) + ['0024'] * r.randint(0, 12)
        elif k < 0.80: out += ['0002'] * 20 + ['0022', '0002', '0022', '0002'] * 3 + ['0008'] * 30
        elif k < 0.88: out += ['0020'] * r.randint(4, 25)
        else: out += ['0000'] * r.randint(10, 50)
    return [f'{p} 0000' for p in out[:n]]


def dc_starts(game, g):
    """level starts for a Disney game (recordings/ is not in git): COI's and QS's from their bot
    recordings (bot-...-rR-A-NN: the first of each round/act), WOI's from its level-select recipe (the
    title's inputs, the stage poked at its load: level_select.json)"""
    rec = os.path.join(g, 'recordings'); os.makedirs(rec, exist_ok=True)
    if game == 'woi':
        import json
        ls = json.load(open(os.path.join(g, 'level_select.json')))
        pl = ['0000 0000'] * 1300
        for at, btn, ln in ls['code']:
            b = {'UP': 1, 'DOWN': 2, 'LEFT': 4, 'RIGHT': 8, 'B': 0x10, 'C': 0x20, 'A': 0x40, 'START': 0x80}[btn]
            for k in range(at, at + ln): pl[k] = f'{b:04X} 0000'
        for name, pk in ls['stages']:
            n = 'S' + name.split()[-1]
            if os.path.exists(os.path.join(rec, f'start-{n}.polls')): continue
            open(os.path.join(rec, f'start-{n}.polls'), 'w').write('\n'.join(pl + ['0000 0000'] * 600) + '\n')
            open(os.path.join(rec, f'start-{n}.poke'), 'w').write(pk + '\n')
        return
    import re
    seen = set()
    for p in sorted(glob.glob(os.path.join(rec, 'bot-*-r*-*-*.polls'))):
        m = re.search(r'-r(\d+)-(\d+)-\d+\.polls$', p)
        if not m or m.groups() in seen: continue
        seen.add(m.groups()); n = f'R{m.group(1)}-{m.group(2)}'.replace('-', '_')
        if not os.path.exists(os.path.join(rec, f'start-{n}.polls')): shutil.copy(p, os.path.join(rec, f'start-{n}.polls'))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('game'); ap.add_argument('--runs', type=int, default=10); ap.add_argument('--secs', type=int, default=60)
    ap.add_argument('--every', type=int, default=240); ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--levels', default='')
    ap.add_argument('--plan', default='', help='a game state for the runs (PLANS: super, knux, tails, fire...)')
    ap.add_argument('--first', type=int, default=0, help='runs FIRST.. (--disc: runs a disc build did not use)')
    ap.add_argument('--reseed', action='store_true', help='replay only the runs kept earlier, for their seeds')
    ap.add_argument('--disc', action='store_true', help="the runs done replayed on the game's own disc against "
                    "the cartridge (disc_vs_cart.py, the same teleports): runs that follow, per level")
    ap.add_argument('--dry', action='store_true', help='measure only: keep no bitmap (--every 0: no teleports)')
    a = ap.parse_args()
    global GAME; GAME = a.game
    g = os.path.join(ROOT, 'games', a.game)
    if a.game in DISNEY: dc_starts(a.game, g)
    import json
    rom = os.path.join(ROMS, json.load(open(os.path.join(g, 'sidebyside.json')))['rom'])
    tr = os.path.join(g, 'build-trace/genrecomp_build/genrecomp_trace')
    cover = os.path.join(g, 'build/cover'); os.makedirs(cover, exist_ok=True)
    work = os.path.join(ROOT, 'build/coverage/teleport', a.game); os.makedirs(work, exist_ok=True)
    pl = None
    if a.plan:
        if a.plan not in PLANS.get(a.game, {}): sys.exit(f'{a.game}: no plan {a.plan} (plans: {", ".join(PLANS.get(a.game, {}))})')
        pl = PLANS[a.game][a.plan]
        if len(pl) > 2 and not a.levels: a.levels = ','.join(pl[2])      # a plan for some zones only
    tag = lambda lv: f'{lv}-{a.plan}' if a.plan else lv
    if a.game in ZONES:                           # the zone starts (recordings/ is not in git): made from a level's start
        base, zs = ZONES[a.game]; rec = os.path.join(g, 'recordings')
        for name, z in zs.items():
            if not os.path.exists(os.path.join(rec, f'start-{name}.polls')):
                shutil.copy(os.path.join(rec, f'start-{base}.polls'), os.path.join(rec, f'start-{name}.polls'))
                open(os.path.join(rec, f'start-{name}.poke'), 'w').write(f'FFF600=8C00:FFFE10={z}\n')
    if a.game in MENUS:
        mk, zs = MENUS[a.game]; rec = os.path.join(g, 'recordings')
        for name, z in zs.items():
            if not os.path.exists(os.path.join(rec, f'start-{name}.polls')):
                open(os.path.join(rec, f'start-{name}.polls'), 'w').write('\n'.join(mk()) + '\n')
                open(os.path.join(rec, f'start-{name}.poke'), 'w').write(f'FFF600=8C00:FFFE10={z}\n')
    starts = sorted(p for p in glob.glob(os.path.join(g, 'recordings/start-*.polls'))
                    if '-' not in os.path.basename(p)[6:-6])          # the plain starts (no grid-/dbg- variants)
    if a.levels: starts = [p for p in starts if os.path.basename(p)[6:-6] in a.levels.split(',')]
    if not starts: sys.exit(f'{a.game}: no level starts (games/{a.game}/recordings/start-*.polls)')
    have = 0
    for f in glob.glob(os.path.join(cover, '*.bin')): have |= bits(f)
    have0 = bin(have).count('1')
    print(f'{a.game}: {len(starts)} levels x {a.runs} runs, {a.secs} s each, a teleport every {a.every} frames; '
          f'{have0} instructions executed so far', flush=True)

    def run(job):
        p, i = job; lv = os.path.basename(p)[6:-6]
        seed = zlib.crc32(f"{a.game}:{lv}:{a.plan + ':' if a.plan else ''}{i}".encode()) & 0x7FFFFFFF
        base = os.path.join(work, f'{tag(lv)}-{i}')
        start = open(p).read().splitlines()[:entry(tr, rom, p, work)]   # up to its act, + 1 s
        open(base + '.polls', 'w').write('\n'.join(start + play(seed, a.secs * 60, bool(a.plan))) + '\n')
        pk = [open(p[:-6] + '.poke').read().strip()] if os.path.exists(p[:-6] + '.poke') else []
        if pl and pl[0]: pk.append(pl[0])
        if pk: open(base + '.poke', 'w').write(';'.join(pk) + '\n')
        bm = base + '.bin'
        if os.path.exists(base + '.done') and not a.reseed: return lv, i, None   # done in an earlier session
        if os.path.exists(bm): os.remove(bm)
        env = {**os.environ, **DISNEY.get(a.game, (None, {}))[1],
               'PS_POLL_REPLAY': base + '.polls', 'PS_PCCOVER': bm, 'PS_TELE_SET': tele_set(a.game, pl),
               'PS_TELEPORT': f'{TELE[a.game]},{a.every},{seed},{len(start)}' + (',' + ROUND[a.game] if a.game in ROUND else '')
               if a.every else ''}   # from the start's end
        n = len(start) + a.secs * 60
        if a.every: open(base + '.tele', 'w').write(env['PS_TELEPORT'] + '\n')
        if env['PS_TELE_SET']: open(base + '.set', 'w').write(env['PS_TELE_SET'] + '\n')   # what replays it (--disc, sidebyside)
        env['PS_POLL_STOP'] = str(n - 1)              # the run ends at its last poll (no idle tail)
        subprocess.run([tr, '--headless', '--frames', str(n * 3 + 600), '--trace-out', base + '.seeds', rom], env=env,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=1800)
        return lv, i, bm

    jobs = [(p, i) for p in starts for i in range(a.first, a.first + a.runs)]
    with ThreadPoolExecutor(a.jobs) as ex:        # each level's entry once, before its runs (in the runs, several
        list(ex.map(lambda p: entry(tr, rom, p, work), starts))   # read it while one still wrote it)
    if a.disc: return disc(a, g, rom, work, jobs, tag)
    if a.reseed:                                  # the kept runs again (deterministic), for their function entries
        jobs = [(p, i) for p, i in jobs if os.path.exists(os.path.join(cover, f'tp-{tag(os.path.basename(p)[6:-6])}-{i}.bin'))]
        with ThreadPoolExecutor(a.jobs) as ex: list(ex.map(run, jobs))
        sd = [os.path.join(work, f'{tag(os.path.basename(p)[6:-6])}-{i}.seeds') for p, i in jobs]
        open(os.path.join(work, 'kept.seeds'), 'w').writelines(l for f in sd if os.path.exists(f) for l in open(f))
        print(f'{a.game}: {len(jobs)} kept runs replayed; seeds in {work}/kept.seeds (merge_seeds.py)'); return
    per = {}
    with ThreadPoolExecutor(a.jobs) as ex:
        for lv, i, bm in ex.map(run, jobs):
            if bm is None: continue
            if not os.path.exists(bm): print(f'  {lv} run {i}: no bitmap (the tracer failed)', flush=True); continue
            b = bits(bm); new = b & ~have
            k = bin(new).count('1')
            if k and not a.dry:
                have |= b; shutil.copy(bm, os.path.join(cover, f'tp-{tag(lv)}-{i}.bin'))
                with open(os.path.join(work, 'kept.seeds'), 'a') as f: f.write(open(bm[:-4] + '.seeds').read())
            per[lv] = per.get(lv, 0) + k
            if not a.dry: open(bm[:-4] + '.done', 'w').write(f'{k}\n')
            print(f'  {lv} run {i}: {k} new instructions' + (' (kept)' if k and not a.dry else ''), flush=True)
    tot = bin(have).count('1') - have0
    print(f'{a.game}: +{tot} instructions executed ({have0} -> {have0 + tot}); by level: ' +
          ', '.join(f'{lv} +{k}' for lv, k in per.items()))


def disc(a, g, rom, work, jobs, tag=lambda lv: lv):
    """each run done (its .polls, .tele) on build/megacd/GAME/GAME.cue after the one-game disc's boot, against the
    cartridge, PS_TELEPORT on both sides; a level's runs that follow, and the first fault of each that does not"""
    cue = os.path.join(ROOT, 'build/megacd', a.game, a.game + '.cue')
    if not os.path.exists(cue): sys.exit(f'{a.game}: no disc ({cue}: game_disc.sh {a.game})')
    pre = os.path.join(work, 'pre_boot.polls')        # the one-game disc's boot: 486 reads idle, Start twice
    open(pre, 'w').write('0000 0000\n' * 486 + '0080 0000\n' * 2)
    dvc = os.path.join(ROOT, 'engine/tools/megacd/disc_vs_cart.py')
    runs = [(tag(os.path.basename(p)[6:-6]), i) for p, i in jobs
            if os.path.exists(os.path.join(work, f'{tag(os.path.basename(p)[6:-6])}-{i}.done'))]

    def one(job):
        lv, i = job; base = os.path.join(work, f'{lv}-{i}')
        c = open(base + '.tele').read().strip(); t = c.split(',')   # the cartridge's; the disc's from the start's end
        t[-1] = str(int(t[-1]) + 488)                                # after its boot reads (DISC_TELEPORT: the disc only)
        env = {**os.environ, 'PS_TELEPORT': c, 'DISC_TELEPORT': ','.join(t)}
        if os.path.exists(base + '.poke'): env['GENRECOMP_POKE'] = open(base + '.poke').read().strip()
        if os.path.exists(base + '.set'): env['PS_TELE_SET'] = open(base + '.set').read().strip()
        r = subprocess.run([sys.executable, dvc, cue, pre, rom, base + '.polls'], env=env, capture_output=True,
                           text=True, timeout=3600)
        out = (r.stdout + r.stderr).strip().splitlines()
        last = out[-1] if out else 'no result'
        open(base + '.disc', 'w').write('\n'.join(out) + '\n')
        return lv, i, 'follows the cartridge' in last, last

    per = {}
    with ThreadPoolExecutor(a.jobs) as ex:
        for lv, i, ok, last in ex.map(one, runs):
            per.setdefault(lv, []).append(ok)
            print(f'  {lv} run {i}: ' + ('follows' if ok else last[:160]), flush=True)
    print(f'{a.game} disc: ' + ', '.join(f'{lv} {sum(v)}/{len(v)}' for lv, v in per.items()))
    print(f'{a.game} disc: {sum(sum(v) for v in per.values())}/{sum(len(v) for v in per.values())} runs follow')


if __name__ == '__main__':
    main()
