#!/usr/bin/env python3
"""play_levels.py serve [GAME...] | list [GAME...] | stats [GAME...] | play GAME LEVEL: play coverage - which levels of each game the
owner's plays reach, and a level played live from its level-select start, recorded as a play.

  serve   a page in the browser (127.0.0.1:8765): every level a coloured tile in the game's play order, by its name;
          a click plays it. The page opens at once; coverage is worked out behind it (the page says so).
  list    the same in the terminal.
  stats   plays per level from build/coverage/plays.sqlite (a row per recording and level: reads there, completed).
  play    the level played on the cartridge itself (the reference player, a window): its start replayed at full
          speed up to the level (PS_RESUME), then the player's; the whole session recorded (PS_POLL_RECORD) as
          games/GAME/recordings/play-level-LEVEL-<date>.polls (+ .poke for SHK's RAM starts). Played on the
          cartridge, it replays on the cartridge exactly - the scoreboard and the disc builds take it as a play
          (recorded on a native port, plays parted from the cartridge: its timing before the level is not the same).
Coverage: every start and play replayed on the cartridge, its (game mode, zone/act) runs logged; a level is played
(green) when a play reaches its act's bonus count or the next act, partly (orange) when it only reaches it. Cached
in build/coverage/GAME.json (only new recordings are replayed).
"""
import glob, json, os, subprocess, sys, tempfile, threading, time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
REF = os.path.join(ROOT, 'games/sh1/build-trace/genrecomp_build/genrecomp_ref')
GAMES = ['sh1', 'sh2', 'sh3', 'shk', 'shk1', 'shk2', 'sh3k']
NAMES = {'sh1': 'SH1', 'sh2': 'SH2', 'sh3': 'SH3', 'shk': 'SHK',
         'shk1': 'SHK1', 'sh3k': 'SH3K', 'shk2': 'SHK2'}
ZONES = {   # level code -> its name, per game family
    'S1': {'GHZ': 'Green Hill', 'MZ': 'Marble', 'SYZ': 'Spring Yard', 'LZ': 'Labyrinth', 'SLZ': 'Star Light',
           'SBZ': 'Scrap Brain', 'FZ': 'Final Zone', 'SS': 'Special Stage'},
    'S2': {'EHZ': 'Emerald Hill', 'CPZ': 'Chemical Plant', 'ARZ': 'Aquatic Ruin', 'CNZ': 'Casino Night',
           'HTZ': 'Hill Top', 'MCZ': 'Mystic Cave', 'OOZ': 'Oil Ocean', 'MTZ': 'Metropolis', 'SCZ': 'Sky Chase',
           'WFZ': 'Wing Fortress', 'DEZ': 'Death Egg', 'SS': 'Special Stage'},
    'S3': {'AIZ': 'Angel Island', 'HCZ': 'Hydrocity', 'MGZ': 'Marble Garden', 'CNZ': 'Carnival Night',
           'ICZ': 'IceCap', 'LBZ': 'Launch Base', 'SPEC34': 'Special Stage', 'SPEC2C': 'Bonus Stage',
           'ALZ': 'Azure Lake (competition)', 'BPZ': 'Balloon Park (competition)',
           'DPZ': 'Desert Palace (competition)', 'CGZ': 'Chrome Gadget (competition)',
           'EMZ': 'Endless Mine (competition)', 'Z13': 'Zone $13'},
    'SK': {'MHZ': 'Mushroom Hill', 'FBZ': 'Flying Battery', 'SOZ': 'Sandopolis', 'LRZ': 'Lava Reef',
           'SSZ': 'Sky Sanctuary', 'DEZ': 'Death Egg', 'DDZ': 'The Doomsday'},
}
FAMILY = {'sh1': 'S1', 'shk1': 'S1', 'sh2': 'S2', 'shk2': 'S2', 'sh3': 'S3', 'shk': 'SK', 'sh3k': 'S3'}
S1 = 'GHZ1 GHZ2 GHZ3 MZ1 MZ2 MZ3 SYZ1 SYZ2 SYZ3 LZ1 LZ2 LZ3 SLZ1 SLZ2 SLZ3 SBZ1 SBZ2 SBZ3 FZ SS1'
S2 = 'EHZ1 EHZ2 CPZ1 CPZ2 ARZ1 ARZ2 CNZ1 CNZ2 HTZ1 HTZ2 MCZ1 MCZ2 OOZ1 OOZ2 MTZ1 MTZ2 MTZ3 SCZ WFZ DEZ SS1'
ORDER = {'sh1': S1, 'shk1': S1, 'sh2': S2, 'shk2': S2,             # each game's play order, stages after
         'sh3': 'AIZ1 AIZ2 HCZ1 HCZ2 MGZ1 MGZ2 CNZ1 CNZ2 ICZ1 ICZ2 LBZ1 LBZ2 SPEC34 SPEC2C ALZ BPZ DPZ CGZ EMZ Z13',
         'shk': 'MHZ1 MHZ2 FBZ1 FBZ2 SOZ1 SOZ2 LRZ1 LRZ2 SSZ DEZ1 DEZ2 DDZ'}
FRONT = {'00', '04', '24', '28', '4C'}                   # SEGA, title, menus, data select: not a level


def nice(g, code):
    """GHZ1 -> Green Hill Zone, act 1; SS1 -> Special Stage; FZ -> Final Zone"""
    z = ZONES.get(FAMILY.get(g, ''), {})
    if code in z: return z[code]
    base, act = code.rstrip('0123456789'), code[len(code.rstrip('0123456789')):]
    name = z.get(base)
    if not name: return code
    if 'Stage' in name or 'Zone' in name or '(' in name: return name
    return f'{name} Zone' + (f', act {act}' if act else '')


def rom_of(g):
    sbs = json.load(open(os.path.join(ROOT, 'games', g, 'sidebyside.json')))
    return next(p for p in (os.path.join(ROOT, 'roms', sbs['rom']), os.path.join(ROOT, '..', 'roms', sbs['rom'])) if os.path.exists(p)), sbs


def segments(w):
    """the (mode, zone/act) runs of a watched replay, in order: [[mode, key, reads], ...] (front modes left out)"""
    seg = []
    for r in sorted(w):
        mode, za = w[r][:2]
        m = '%02X' % (int(mode, 16) & 0x7F)                # $8C (loading) as $0C
        if m in FRONT: continue
        if seg and seg[-1][:2] == [m, za]: seg[-1][2] += 1
        else: seg.append([m, za, 1])
    return seg


def watch(g, polls):
    """read -> (mode, zone/act, timer, score) of a recording replayed on the cartridge (its .poke applied)"""
    rom, _ = rom_of(g)
    t = tempfile.mkdtemp(prefix='pl'); w = os.path.join(t, 'w.txt')
    env = {**os.environ, 'PS_POLL_REPLAY': polls, 'PS_WATCH': w + ':F600,FE10+2,FE22+4,FE26+4'}
    pk = polls[:-6] + '.poke'
    if os.path.exists(pk): env['GENRECOMP_POKE'] = open(pk).read().strip()
    n = sum(1 for _ in open(polls))
    subprocess.run([REF, '--headless', '--frames', str(n * 2 + 900), rom], env=env,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return read_watch(w)


def read_watch(w):
    """complete, well-formed lines only: the game may be writing the last one"""
    out = {}
    if os.path.exists(w):
        for l in open(w):
            f = l.split()
            if not l.endswith('\n') or len(f) < 6 or len(f[2]) != 2 or len(f[3]) != 4 or len(f[4]) != 8: continue
            if int(f[0]) not in out: out[int(f[0])] = (f[2], f[3], f[4], f[5])
    return out


def cleared(w, lv):
    """the act's bonus count: in the level, the timer ($FFFE22) stopped while the score ($FFFE26) goes up - only the
    end of an act does both (a pause or a death stops the timer, the score stays) - SH1, 2, 3, SHK alike"""
    rs = [r for r in sorted(w) if ('%02X' % (int(w[r][0], 16) & 0x7F), w[r][1]) == tuple(lv)]
    for a, b in zip(rs, rs[30:]):
        if w[a][2] == w[b][2] and int(w[b][3], 16) > int(w[a][3], 16): return True
    return False


def starts(g):
    found = {os.path.basename(p)[6:-6]: p for p in glob.glob(os.path.join(ROOT, 'games', g, 'recordings', 'start-*.polls'))
             if '-' not in os.path.basename(p)[6:-6]}
    order = ORDER.get(g, '').split()
    return dict(sorted(found.items(), key=lambda kv: (order.index(kv[0]) if kv[0] in order else len(order), kv[0])))


LOCK = threading.Lock()
DB = os.path.join(ROOT, 'build', 'coverage', 'plays.sqlite')


def db():
    """plays.sqlite: a row per recording and level it reaches (reads there, completed); kept in step by coverage()"""
    import sqlite3
    os.makedirs(os.path.dirname(DB), exist_ok=True)
    con = sqlite3.connect(DB)
    con.execute('CREATE TABLE IF NOT EXISTS visits (game TEXT, level TEXT, recording TEXT, reads INTEGER, '
                'completed INTEGER, recorded TEXT, PRIMARY KEY (game, level, recording))')
    return con


def counts(g):
    """level -> (plays reaching it, plays completing it)"""
    with LOCK:
        con = db()
        out = {lv: (n, c) for lv, n, c in con.execute(
            'SELECT level, COUNT(*), SUM(completed) FROM visits WHERE game = ? GROUP BY level', (g,))}
        con.close()
    return out


def coverage(g, progress=None):
    """per level: (name, its (mode, key), status 'done' / 'part' / 'never', plays reaching it); only new recordings
    replayed (progress(done, total) as they finish)"""
    rec = os.path.join(ROOT, 'games', g, 'recordings')
    cache = os.path.join(ROOT, 'build', 'coverage', g + '.json'); os.makedirs(os.path.dirname(cache), exist_ok=True)
    with LOCK:
        c = json.load(open(cache)) if os.path.exists(cache) else {}
    if c.get('v') != 5: c = {'v': 5, 'starts': {}, 'plays': {}}
    jobs = [('s', n, p) for n, p in starts(g).items() if n not in c['starts'] or c['starts'][n]['mtime'] < os.path.getmtime(p)]
    jobs += [('p', os.path.basename(p), p) for p in sorted(glob.glob(os.path.join(rec, 'play-*.polls')))
             if os.path.basename(p) not in c['plays'] or c['plays'][os.path.basename(p)]['mtime'] < os.path.getmtime(p)]
    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(6) as ex:
        for i, ((kind, name, p), w) in enumerate(zip(jobs, ex.map(lambda j: watch(g, j[2]), jobs))):
            seg = segments(w)
            if kind == 's':                                  # a start's level: the first it enters (SS1 goes back
                lvl = next((x[:2] for x in seg if x[2] >= 30), None)   # to Emerald Hill after the special stage)
                first = next((r for r in sorted(w) if lvl and ['%02X' % (int(w[r][0], 16) & 0x7F), w[r][1]] == lvl), None)
                c['starts'][name] = {'mtime': os.path.getmtime(p), 'level': lvl, 'first': first}
            else:
                keys = {tuple(x[:2]) for x in seg}
                c['plays'][name] = {'mtime': os.path.getmtime(p), 'seg': seg,
                                    'cleared': [list(k) for k in keys if cleared(w, k)]}
            if progress: progress(i + 1, len(jobs))
    with LOCK:
        json.dump(c, open(cache, 'w'), indent=1)
    rows, visits = [], []
    for name in starts(g):
        lv = c['starts'].get(name, {}).get('level'); st = 'never'; plays = []
        for b, v in c['plays'].items():
            seg = v['seg']; idx = [i for i, s_ in enumerate(seg) if lv and s_[:2] == lv]
            if not idx or sum(seg[i][2] for i in idx) < 30: continue     # half a second there at least
            plays.append(b)
            done = idx[-1] + 1 < len(seg) or lv in v.get('cleared', [])  # the act's bonus count, or on
            if done: st = 'done'
            elif st == 'never': st = 'part'
            visits.append((g, name, b, sum(seg[i][2] for i in idx), int(done),
                           time.strftime('%Y-%m-%d %H:%M', time.localtime(v['mtime']))))
        rows.append((name, lv, st, plays))
    with LOCK:                                           # the database follows the recordings as they are now
        con = db(); con.execute('DELETE FROM visits WHERE game = ?', (g,))
        con.executemany('INSERT OR REPLACE INTO visits VALUES (?, ?, ?, ?, ?, ?)', visits); con.commit(); con.close()
    return rows


def cmd_stats(games):
    for g in games:
        if not os.path.isdir(os.path.join(ROOT, 'games', g)) or not starts(g): continue
        coverage(g); n = counts(g)                       # the database brought up to date first (cached: quick)
        print(f'\n{NAMES.get(g, g)}')
        for name in starts(g):
            p, c = n.get(name, (0, 0))
            print(f'  {nice(g, name):34s} {p:3d} plays  {c or 0:3d} to the end')


COL = {'done': '\033[32m', 'part': '\033[38;5;208m', 'never': '\033[31m'}
WORD = {'done': 'played', 'part': 'partly played', 'never': 'never played'}


def cmd_list(games):
    i = 0; menu = []
    for g in games:
        if not os.path.isdir(os.path.join(ROOT, 'games', g)) or not starts(g): continue
        rows = coverage(g)
        n = {k: sum(1 for r in rows if r[2] == k) for k in WORD}
        print(f'\n{NAMES.get(g, g)}: {n["done"]} played, {n["part"]} partly, {n["never"]} never (of {len(rows)})')
        for name, lv, st, plays in rows:
            i += 1; menu.append((g, name))
            print(f'  {COL[st]}{i:3d}  {nice(g, name):34s} {WORD[st]}{f" ({len(plays)})" if plays else ""}\033[0m')
    json.dump(menu, open(os.path.join(ROOT, 'build', 'coverage', 'menu.json'), 'w'))


def cmd_play(g, level):
    p = starts(g).get(level)
    if not p: sys.exit(f'{g}: no level {level} ({" ".join(starts(g))})')
    cache = os.path.join(ROOT, 'build', 'coverage', g + '.json')
    st = (json.load(open(cache)).get('starts', {}) if os.path.exists(cache) else {}).get(level, {})
    if st.get('first') is None or st.get('mtime', 0) < os.path.getmtime(p):     # not worked out yet: now
        w = watch(g, p); seg = segments(w)
        lvl = next((x[:2] for x in seg if x[2] >= 30), None)
        if not lvl: sys.exit(f'{g} {level}: its start never reaches the level')
        st = {'level': lvl, 'first': next(r for r in sorted(w) if ['%02X' % (int(w[r][0], 16) & 0x7F), w[r][1]] == lvl)}
    lv, n = tuple(st['level']), st['first'] + 60          # a second into the level: then the player's
    rom, _ = rom_of(g)
    out = os.path.join(ROOT, 'games', g, 'recordings', f'play-level-{level}-{time.strftime("%Y%m%d-%H%M%S")}.polls')
    live = os.path.join(tempfile.mkdtemp(prefix='pl'), 'live.txt')
    env = {**os.environ, 'PS_RESUME': f'{p}:{n}', 'PS_RESUME_PAUSE': '1', 'PS_POLL_RECORD': out,
           'PS_WATCH': live + ':F600,FE10+2,FE22+4,FE26+4'}
    pk = p[:-6] + '.poke'
    if os.path.exists(pk):
        env['GENRECOMP_POKE'] = open(pk).read().strip()
        open(out[:-6] + '.poke', 'w').write(open(pk).read())
    print(f'{NAMES.get(g, g)}, {nice(g, level)}: on the cartridge, in a window. It closes by itself once the act is\n'
          f'done (or quit any time). Recording: {os.path.relpath(out, ROOT)}')
    proc = subprocess.Popen([REF, rom], env=env)
    if sys.platform == 'darwin':                          # in front (builds before SDL_RaiseWindow opened behind)
        time.sleep(1.5)
        subprocess.run(['osascript', '-e', f'tell application "System Events" to set frontmost of (first process whose '
                        f'unix id is {proc.pid}) to true'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    done = None
    while proc.poll() is None:                            # the act's bonus count, or 5 s in the next act: done
        time.sleep(1)
        lw = {r: v for r, v in read_watch(live).items() if r > n}
        s2 = segments(lw)
        here = [i for i, x in enumerate(s2) if tuple(x[:2]) == lv]
        nxt = s2[here[-1] + 1:] if here else []
        if done is None and (cleared(lw, lv) or (nxt and sum(x[2] for x in nxt) >= 300)):
            done = time.time(); print('act complete')
            open(os.path.join(ROOT, 'build', 'coverage', 'last_close.txt'), 'w').write(
                f'{g} {level}: level {lv}, after it {nxt[:6]}, segments {s2[-8:]}\n')
        if done and time.time() - done > 4: proc.terminate(); proc.wait(); break
    reads = sum(1 for _ in open(out)) if os.path.exists(out) else 0
    if reads <= n + 60:
        for f in (out, out[:-6] + '.poke'):
            if os.path.exists(f): os.remove(f)
        print('nothing played: recording dropped')
    else:
        print(f'saved: {os.path.relpath(out, ROOT)} ({reads} reads){" - completed" if done else ""}')


def cmd_serve(games, port=8765):
    """a page on 127.0.0.1: every game's levels as coloured tiles; a click plays that level (one at a time). Coverage is
    worked out in the background: the page opens at once and fills in."""
    import http.server, urllib.parse, webbrowser, html
    games = [g for g in games if os.path.isdir(os.path.join(ROOT, 'games', g)) and starts(g)]
    state = {'playing': None, 'rows': {}, 'prog': {}, 'error': None}
    def work(gs):
        for g in gs:
            state['prog'][g] = (0, 0)
            try: state['rows'][g] = coverage(g, lambda d, t, g=g: state['prog'].__setitem__(g, (d, t)))
            except BaseException as e: state['error'] = f'{NAMES.get(g, g)} coverage: {e}'; state['rows'][g] = []
            state['prog'].pop(g, None)
    threading.Thread(target=work, args=(games,), daemon=True).start()
    def page():
        css = (':root{--bg:#f3f4f7;--panel:#fff;--ink:#161a24;--muted:#5d6475;--line:#dde1ea;--ok:#1f8a4c;'
               '--part:#b35c00;--bad:#c2372d}'
               '@media (prefers-color-scheme:dark){:root{--bg:#10131a;--panel:#181c26;--ink:#e8ebf2;--muted:#9aa1b2;--line:#2a3040;'
               '--ok:#5fd08f;--part:#f0a050;--bad:#ff7a6e;color-scheme:dark}}'
               'body{background:var(--bg);color:var(--ink);font:15px Inter,system-ui,-apple-system,sans-serif;margin:0;'
               'padding:24px max(16px,env(safe-area-inset-left)) 40px}.wrap{max-width:1100px;margin:0 auto;display:grid;gap:16px}'
               'h1{font:700 26px "Space Grotesk",system-ui,sans-serif;margin:0}.lede{color:var(--muted);margin:4px 0 0;max-width:72ch}'
               '.legend{display:flex;gap:18px;color:var(--muted);font-size:13px}.legend i{display:inline-block;width:12px;height:12px;border-radius:3px;margin-right:6px;vertical-align:-1px}'
               '.game{background:var(--panel);border:1px solid var(--line);border-radius:10px;padding:16px;display:grid;gap:12px}'
               '.ghead{display:flex;justify-content:space-between;align-items:baseline;flex-wrap:wrap;gap:6px}'
               '.ghead h2{font:700 18px "Space Grotesk",system-ui,sans-serif;margin:0}.count{color:var(--muted);font-size:13px}'
               '.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:8px}'
               'a.lv{display:grid;gap:4px;padding:9px 10px;border-radius:8px;border:1px solid var(--line);text-decoration:none;color:var(--ink);background:var(--bg)}'
               'a.lv:hover,a.lv:focus{outline:2px solid var(--ink)}a.lv b{font-weight:600;font-size:14px;line-height:1.25}'
               'a.lv small{font:12px ui-monospace,Menlo,monospace;color:var(--muted)}a.lv span{font-size:12px}a.lv i{height:6px;border-radius:2px}'
               '.done i{background:var(--ok)}.done span{color:var(--ok)}.part i{background:var(--part)}.part span{color:var(--part)}'
               '.never i{background:var(--bad)}.never span{color:var(--bad)}.wait{color:var(--muted)}'
               '.busy{position:fixed;inset:0;background:#000b;color:#fff;display:grid;place-items:center;font-size:20px;padding:24px;text-align:center}')
        out = ['<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">'
               '<title>Play Coverage</title><style>' + css + '</style><div class="wrap"><header><h1>Play Coverage</h1>'
               '<p class="lede">Every level and whether one of your plays reaches it, in each game\'s order. Click a level: '
               'it opens on the cartridge in a window, a second into the level, and records. Finish the act (it closes by '
               'itself) or quit the window, and this page comes back with the new colour.</p></header>'
               '<div class="legend"><span><i style="background:var(--ok)"></i>played to the end</span><span><i style="background:var(--part)">'
               '</i>partly played</span><span><i style="background:var(--bad)"></i>never played</span></div>']
        refresh = bool(state['playing']) or any(g not in state['rows'] for g in games)
        if state['error']:
            out.append(f'<p style="color:var(--bad)">Last level: {html.escape(state["error"])}</p>')
        if state['playing']:
            out.append(f'<div class="busy">Playing {html.escape(state["playing"])}<br>finish the act or close the game window</div>')
        for g in games:
            rows = state['rows'].get(g)
            if rows is None:
                d, t = state['prog'].get(g, (0, 0))
                out.append(f'<section class="game"><div class="ghead"><h2>{NAMES.get(g, g)}</h2></div><div class="wait">'
                           f'working out which levels your plays reach{f" - {d} of {t} recordings" if t else ""}...</div></section>')
                continue
            n = {k: sum(1 for r in rows if r[2] == k) for k in WORD}
            out.append(f'<section class="game"><div class="ghead"><h2>{NAMES.get(g, g)}</h2><span class="count">'
                       f'{n["done"]} played · {n["part"]} partly · {n["never"]} never</span></div><div class="grid">')
            for name, lv, st, plays in rows:
                out.append(f'<a class="lv {st}" href="/play?g={g}&l={name}"><b>{html.escape(nice(g, name))}</b>'
                           f'<small>{name}</small><i></i><span>{WORD[st]}{f" ({len(plays)})" if plays else ""}</span></a>')
            out.append('</div></section>')
        out.append('</div>')
        if refresh: out.append('<script>setTimeout(()=>location.reload(),2000)</script>')
        return '\n'.join(out).encode()
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            u = urllib.parse.urlparse(self.path); q = urllib.parse.parse_qs(u.query)
            if u.path == '/play' and not state['playing'] and q.get('g') and q.get('l'):
                g, l = q['g'][0], q['l'][0]; state['playing'] = f'{NAMES.get(g, g)}, {nice(g, l)}'
                state['error'] = None
                def run():
                    try: cmd_play(g, l)
                    except BaseException as e:               # (sys.exit included: a thread must not end the page)
                        state['error'] = f'{state["playing"]}: {e}'
                    finally:
                        state['playing'] = None              # back to the list whatever happened
                    state['rows'].pop(g, None)               # then the new play replayed once, the colour updated
                    def again():
                        try: state['rows'][g] = coverage(g)
                        except BaseException as e: state['error'] = f'{NAMES.get(g, g)} coverage: {e}'; state['rows'][g] = []
                    threading.Thread(target=again, daemon=True).start()
                threading.Thread(target=run, daemon=True).start()
                self.send_response(303); self.send_header('Location', '/'); self.end_headers(); return
            body = page(); self.send_response(200); self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Content-Length', str(len(body))); self.end_headers(); self.wfile.write(body)
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', port), H)
    print(f'play coverage: http://127.0.0.1:{port}/ (Ctrl-C to stop)')
    webbrowser.open(f'http://127.0.0.1:{port}/')
    try: srv.serve_forever()
    except KeyboardInterrupt: print('\nstopped'); os._exit(0)        # no wait on the coverage replays still running


if __name__ == '__main__':
    a = sys.argv[1:]
    if not a or a[0] == 'serve': cmd_serve(a[1:] or GAMES)
    elif a[0] == 'list': cmd_list(a[1:] or GAMES)
    elif a[0] == 'play' and len(a) == 3: cmd_play(a[1], a[2])
    elif a[0] == 'stats': cmd_stats(a[1:] or GAMES)
    else: sys.exit(__doc__)
