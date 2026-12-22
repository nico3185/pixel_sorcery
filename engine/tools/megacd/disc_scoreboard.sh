#!/bin/zsh
# disc_scoreboard.sh [GAME...]: the per-game Mega CD discs against the goal, one table. For each game (default
# all: sh1 sh2 sh3 shk shbs sh3k shk2) its own disc is built (game_disc.sh: cached, so only a
# changed game rebuilds) and every recorded play of it (games/<g>/recordings/play-*.polls, the owner's) is run:
#   follows   disc_vs_cart.py: the disc follows the cartridge read by read (game mode, zone, player's x) to the end -
#             the cartridge as its native port, the proven generated C (SHBS's lock-on, no port: GPGX)
#   picture   pair_compare.py: reads whose picture is identical to the native port's (load lag forgiven)
#   sound     pair_compare.py: one-second windows alike
# Goal: every play follows, pictures >= 95% identical, sound >= 90% alike. The one-game discs boot straight into
# the game: the prefix is the 488 reads the boot takes (no menu: Start past the splash). Output: OUTDIR (default build/megacd/scoreboard)
# /scoreboard.md and, per play, OUTDIR/<game>/<play>/ (dvc.txt, the pair report and its worst pictures).
# JOBS=N plays at a time (default 3: each runs four emulators). LEVELS=1: every level too - the level-select starts
# (games/<g>/recordings/start-NAME.polls, the plain ones: no grid-/dbg- variants; SHK's poke RAM) replayed on
# the disc against the cartridge (follows only; OUTDIR/<game>/levels/NAME.txt): a column "levels that follow".
set -eu; setopt pipefail
here=${0:A:h}; root=${here:h:h:h}; cd $root
py=$root/engine/.venv/bin/python; R=${ROMS_DIR:-$root/../roms}
out=${OUT:-$root/build/megacd/scoreboard}; mkdir -p $out; out=${out:A}
games=($@); (( $#games )) || games=(sh1 sh2 sh3 shk shbs sh3k shk2)
jobs_max=${JOBS:-3}
# the boot: 486 reads idle, then Start twice (past the disc's splash into the game)
pre=$out/pre_boot.polls; { for i in {1..486}; do print '0000 0000'; done; print '0080 0000'; print '0080 0000'; } > $pre

typeset -A gdir crom
gdir=(sh1 sh1 sh2 sh2 sh3 sh3 shk shk shbs shk1 sh3k sh3k shk2 shk2)
crom=(sh1 sh1.bin sh2 sh2.bin sh3 sh3.bin shk shk.bin shbs shk_sh1.bin
      sh3k sh3k.bin shk2 shk_sh2.bin)

play() {  # play GAME PLAY.polls
  local g=$1 p=$2 d=$out/$1/${2:t:r} n
  mkdir -p $d; n=$(wc -l < $p)
  python3 $here/disc_vs_cart.py build/megacd/$g/$g.cue $pre $R/$crom[$g] $p > $d/dvc.txt 2>&1 || true
  local rr=(); [[ $g == shbs ]] && rr=(--ref-rom $R/$crom[$g])   # no native port: against its cartridge
  $py engine/tools/pair_compare.py $gdir[$g] $p --disc build/megacd/$g/$g.cue --prefix $pre --reads $n --out $d $rr \
    > /dev/null 2>&1 || true
}

for g in $games; do
  [[ -n ${gdir[$g]:-} ]] || { print -u2 "unknown game $g"; exit 2; }
  rm -rf "${out:?}/${g:?}"; mkdir -p $out/$g
  if $here/game_disc.sh $g > $out/$g/build.log 2>&1 && [[ -f build/megacd/$g/$g.cue ]]; then
    print "$g: built"
    for p in games/$gdir[$g]/recordings/play-*.polls(N); do
      while (( $(jobs -r | wc -l) >= jobs_max )); do sleep 2; done
      play $g $p &
    done
    if [[ -n ${LEVELS:-} && $g != shbs ]]; then      # (SHBS's starts are SH1's levels: not on its disc)
      mkdir -p $out/$g/levels
      for p in games/$gdir[$g]/recordings/start-*.polls(N); do
        n=${p:t:r}; [[ $n == start-*-* ]] && continue    # (a .poke beside it: a RAM start, disc_vs_cart applies it)
        while (( $(jobs -r | wc -l) >= jobs_max * 2 )); do sleep 2; done
        python3 $here/disc_vs_cart.py build/megacd/$g/$g.cue $pre $R/$crom[$g] $p > $out/$g/levels/${n#start-}.txt 2>&1 &
      done
    fi
  else
    print "$g: does not build"
  fi
done
wait

# a triage report for each fault (disc_triage.py: where it parts, the counter's drift, the first RAM difference)
for f in $out/*/*/dvc.txt(N) $out/*/levels/*.txt(N); do
  grep -q FAULT $f || continue
  g=${${f#$out/}%%/*}; n=${f:h:t}; [[ $n == levels ]] && n=start-${f:t:r}
  p=games/$gdir[$g]/recordings/$n.polls; [[ -f $p ]] || continue
  while (( $(jobs -r | wc -l) >= jobs_max )); do sleep 2; done
  python3 $here/disc_triage.py $g $p $out/$g/triage-$n.md > /dev/null 2>&1 &
done; wait

# the table
$py - $out ${games[@]} <<'PY'
import glob, os, re, sys
out, games = sys.argv[1], sys.argv[2:]
rows = ['| game | builds | plays that follow | picture identical | sound alike | levels that follow | first fault |', '|---|---|---|---|---|---|---|']
notes = []
for g in games:
    log = os.path.join(out, g, 'build.log')
    if not os.path.exists(os.path.join(out, g)) or not any(l.startswith(f'{g}: ') and l.rstrip().endswith('.cue')
                                                          for l in open(log)):
        why = [l.strip() for l in open(log) if 'does not fit' in l or 'unknown game' in l or 'did not build' in l] if os.path.exists(log) else []
        rows.append(f'| {g} | no | - | - | - | - | {(why[0][:70] if why else "see build.log")} |'); continue
    plays = sorted(glob.glob(os.path.join(out, g, '*', 'dvc.txt')))
    fol = pi = pn = si = sn = 0; faults = []
    for d in plays:
        t = open(d).read(); name = os.path.basename(os.path.dirname(d))
        if 'follows the cartridge throughout' in t and 'FAULT' not in t: fol += 1
        else:
            m = re.search(r'FAULT at read (\d+)', t)
            faults.append(f'{name}: read {m.group(1)}' if m else f'{name}: {t.strip().splitlines()[-1][:60] if t.strip() else "no result"}')
        rp = os.path.join(os.path.dirname(d), 'report.md')
        if os.path.exists(rp):
            r = open(rp).read()
            m = re.search(r'\*\*Picture:\*\* (\d+)/(\d+)', r); m2 = re.search(r'\*\*Sound:\*\* (\d+)/(\d+)', r)
            if m: pi += int(m.group(1)); pn += int(m.group(2))
            if m2: si += int(m2.group(1)); sn += int(m2.group(2))
            notes.append(f'- {g} {name}: picture {m.group(1)}/{m.group(2)}' if m else f'- {g} {name}: no picture')
    pct = lambda a, b: f'{a / b:.0%} ({a}/{b})' if b else '-'
    mark = lambda a, b, goal: ('' if not b else (' ✓' if a / b >= goal else ' ✗'))
    lv = sorted(glob.glob(os.path.join(out, g, 'levels', '*.txt'))); lf = []
    for f in lv:
        t = open(f).read()
        if not ('follows the cartridge throughout' in t and 'FAULT' not in t):
            m = re.search(r'FAULT at read (\d+)', t); h = 'hung' if 'hung' in t else (f'read {m.group(1)}' if m else 'no result')
            lf.append(f'{os.path.basename(f)[:-4]} {h}')
    lvs = f'{len(lv) - len(lf)}/{len(lv)}{" ✓" if not lf else " ✗"}' if lv else '-'
    faults += [f'level {x}' for x in lf]
    rows.append(f'| {g} | yes | {fol}/{len(plays)}{" ✓" if plays and fol == len(plays) else (" ✗" if plays else " (no plays)")} | '
                f'{pct(pi, pn)}{mark(pi, pn, .95)} | {pct(si, sn)}{mark(si, sn, .90)} | {lvs} | {"; ".join(faults) or "-"} |')
tri = sorted(glob.glob(os.path.join(out, '*', 'triage-*.md')))
txt = '# Per-game discs: scoreboard\n\nGoal: every play follows the cartridge; pictures >= 95% identical; sound >= 90% alike.\n\n' \
      + '\n'.join(rows) + '\n\nPer play:\n' + '\n'.join(notes) + '\n' \
      + ('\nTriage reports (one per fault):\n' + '\n'.join('- ' + os.path.relpath(t, out) for t in tri) + '\n' if tri else '')
open(os.path.join(out, 'scoreboard.md'), 'w').write(txt); print(txt)
PY
