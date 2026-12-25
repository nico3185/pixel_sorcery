#!/bin/zsh
# build_all.sh [-j N] [--check] [TITLE...] — build every title's native port (default: all titles
# with a sidebyside.json; TITLE as play.sh takes it: sh2, shk2, coi...), as play.sh does before playing: the C regenerated where recomp.json or
# the recompiler changed (N titles at a time: the generator is single-threaded), then each title
# compiled with ninja -j N. N: cores to use, default all.
# --check: recomp.sh instead (regenerate, build, self-check against the original): mostly one core
# per title, so P titles at once (-p P, default N/2), each compiling with N/P cores.
# ROMs: ../roms/<"rom" in sidebyside.json> (or TITLE.md/.bin/.gen). Logs: games/TITLE/build_all.log
# --roms DIR: first find the games in DIR (any names, zips too) and put them in ../roms.
# No arguments in a terminal: the build app (macOS: PixelSorcery.app, made by
# engine/tools/macapp/make_app.sh; elsewhere the terminal screen build_ui.py); --tui: the
# terminal screen; --menu: the plain menu. Progress: a bar per title.
# --play: then play the (first) title when its build succeeded; the app has Play/Rebuild per title.
# --roundtrip: then rebuild each title's ROM from the generator's decoding (roundtrip.py --e2e: one
# assembly source, m68k-elf-as) and compare it with the original ROM by SHA-1 - a column in the table.
# --coverage: then measure each title's instruction coverage (kpi.py: R = reachable code run by verified
# recordings, A = all converted code), with the change since the last measurement
# (games/TITLE/build/coverage_last.txt) - a column in the table; kpi.py adds the numbers to docs/kpi/history.csv.
set -u; export LC_NUMERIC=C   # printf: a decimal point whatever the locale
here=${0:A:h:h:h}; [[ $OSTYPE == (msys|cygwin)* ]] && here=$(cygpath -m $here)   # MSYS2: C:/... paths, native Windows python and tools read them too
jobs=$(sysctl -n hw.ncpu 2>/dev/null || nproc); check=0; titles=(); par=; romdir=
if [[ -r /proc/meminfo ]]; then   # Linux, MSYS2: no more compilers than free memory holds (a generated file can take 1.5 GB in cc1)
  mem=$(awk '/^MemAvailable:/ {a = $2} /^MemFree:/ {f = $2} END {print a ? a : f}' /proc/meminfo)
  (( mem / 1500000 < jobs )) && jobs=$(( mem / 1500000 > 0 ? mem / 1500000 : 1 ))
fi
menu=0; play=0; roundtrip=0; coverage=0
if (( $# == 0 )) && [[ -t 0 && -t 1 ]]; then   # the build app (macOS), else the terminal screen
  app="$here/launchers/build/PixelSorcery.app"
  if [[ $(uname) == Darwin ]] && { [[ -d $app && ! $here/engine/tools/macapp/PixelSorceryBuild.swift -nt $app ]] || $here/engine/tools/macapp/make_app.sh >/dev/null; }; then
    open "$app"; exit 0
  fi
  exec $here/engine/.venv/bin/python $here/engine/tools/build_ui.py
fi
[[ ${1:-} == --tui ]] && exec $here/engine/.venv/bin/python $here/engine/tools/build_ui.py
[[ ${1:-} == --menu ]] && { menu=1; shift; }
ROOT=$here; source $here/engine/tools/titles.zsh
while (( $# )); do
  case $1 in
    -j) jobs=$2; shift ;;
    -j*) jobs=${1#-j} ;;
    --check) check=1 ;;
    --play) play=1 ;;
    --roundtrip) roundtrip=1 ;;
    --coverage) coverage=1 ;;
    -p) par=$2; shift ;;
    --roms) romdir=$2; shift ;;
    -h|--help) sed -n 2,18p $0; exit 0 ;;
    *) t=$(ps_resolve $1) || { print -u2 "unknown or ambiguous title '$1'"; exit 2; }; titles+=($t) ;;
  esac
  shift
done
# a title: a sidebyside.json and either a recomp.json (the Mega Drive recompiler) or its own generator (tools/generate.sh:
# SHCD's disc, SHP's TLCS-900/H recompiler) - run as play.sh and the build app do, without the Mega Drive steps
all=(${(f)"$(cd $here/games && for d in */; do [[ -f $d/sidebyside.json && ( -f $d/recomp.json || -x $d/tools/generate.sh ) ]] && print ${d%/}; done)"})
own_gen() { [[ -x $here/games/$1/tools/generate.sh ]]; }
shelf() {   # a launcher shelf's titles (their PORT, else ID), those that are recompilations
  local t; for t in ${(f)"$(awk -F'|' '$1 ~ /^game / { sub(/^game /, "", $1); p = $8; gsub(/ /, "", p); gsub(/ /, "", $1); print (p == "" ? $1 : p) }' $here/launchers/$1.txt)"}; do
    (( ${all[(Ie)$t]} && ! ${reply[(Ie)$t]} )) && reply+=($t); done
}
if (( menu )); then
  print "PixelSorcery - build the native ports\n"
  codes() { local f o=(); for f in $reply; do o+=(${ps_code[$f]:-$f}); done; print -r -- $o; }
  print "  1) every title (${#all})"; reply=(); shelf sh; print "  2) the sh shelf: $(codes)"
  reply=(); shelf dc; print "  3) the dc shelf: $(codes)"; print "  4) choose titles"
  read "c?titles [1]: "
  case ${c:-1} in
    2) reply=(); shelf sh; titles=($reply) ;;
    3) reply=(); shelf dc; titles=($reply) ;;
    4) for i in {1..$#all}; do printf "  %2d) %-7s %s\n" $i ${ps_code[$all[$i]]:-$all[$i]} "$(ps_name $all[$i])"; done
       read "c?numbers (e.g. 1 3 5): "; for i in ${=c}; do [[ $i == <-> && -n ${all[$i]:-} ]] && titles+=($all[$i]); done ;;
    *) titles=($all) ;;
  esac
  read "c?cores [$jobs of $(sysctl -n hw.ncpu 2>/dev/null || nproc)]: "; [[ -n $c ]] && jobs=$c
  print "  1) build (regenerate the C where stale, compile)\n  2) build + self-check against the original (slower)"
  read "c?mode [1]: "; [[ $c == 2 ]] && check=1
  (( check )) && { read "c?titles at once [$(( jobs / 2 > 0 ? jobs / 2 : 1 ))]: "; [[ -n $c ]] && par=$c; }
  print
fi
[[ $jobs == <-> && $jobs -gt 0 ]] || { print -u2 -- "-j wants a number of cores"; exit 2; }
(( $#titles )) || titles=($all)
py=$here/engine/.venv/bin/python
if [[ -n $romdir ]]; then   # --roms DIR: find the games there by content and put them in ../roms first
  print "ROMs from $romdir:"; $py $here/engine/tools/build_ui.py --prepare $romdir || print "(some ROMs could not be prepared)"
fi
rom_of() {
  local t=$1 c def=$(python3 -c "import json,sys;sys.stdout.write(json.load(open(sys.argv[1])).get('rom',''))" $here/games/$t/sidebyside.json)
  [[ $t == shk1 ]] && $here/games/shk1/tools/ensure_rom.sh $here/../roms >/dev/null 2>&1
  for c in $def $t.md $t.bin $t.gen; do [[ -n $c && -f $here/../roms/$c ]] && { print $here/../roms/$c; return; }; done
}
typeset -A rom result
for t in $titles; do
  [[ -f $here/games/$t/recomp.json ]] || own_gen $t || { print -u2 "no title '$t'"; exit 2; }
  rom[$t]=$(rom_of $t)
done
t0=$SECONDS
stages() {   # stages CODE LOG: recomp.sh's output into LOG, its milestones on screen with the time
  local line s=$SECONDS; : > $2
  printf '  %-7s %3d:%02d  %s\n' $1 0 0 "analysing the ROM, generating C..."
  while IFS= read -r line; do
    print -r -- $line >> $2
    case $line in
      Generated*|z80recomp:*|self-check*|audio:*|native\ port:*|SELF-CHECK*|*error:*|*FAILED*)
        printf '  %-7s %3d:%02d  %s\n' $1 $(( (SECONDS - s) / 60 )) $(( (SECONDS - s) % 60 )) $line
        [[ $line == z80recomp:* ]] && printf '  %-7s %3d:%02d  %s\n' $1 $(( (SECONDS - s) / 60 )) $(( (SECONDS - s) % 60 )) "compiling, then 3000 frames against the original..." ;;
    esac
  done
}
if (( check )); then
  [[ -n $par ]] || par=$(( jobs / 2 > 0 ? jobs / 2 : 1 )); (( par > $#titles )) && par=$#titles
  each=$(( jobs / par > 0 ? jobs / par : 1 ))
  print "regenerate, build, self-check: $par titles at once, $each cores each"
  pids=()
  for t in $titles; do
    [[ -n ${result[$t]:-} ]] && continue
    [[ -n ${rom[$t]} ]] || { result[$t]="no ROM"; continue; }
    if own_gen $t; then                          # SHP, SHC-SMS: their consoles' own self-checks
      case $t in
        shp|shc-sms) result[$t]="self-check: $($here/engine/tools/robust_other.sh $t 2>&1 | tail -1)" ;;
        *) result[$t]="no self-check here (own generator)" ;;
      esac
      continue
    fi
    while (( $#pids >= par )); do   # a free place: the next title starts as soon as one ends
      sleep 1; pids=(${(f)"$(for p in $pids; do kill -0 $p 2>/dev/null && print $p; done)"})
    done
    { PS_JOBS=$each $here/engine/tools/recomp.sh ${rom[$t]} $here/games/$t 2>&1; print "recomp-exit $?"; } | stages ${ps_code[$t]:-$t} $here/games/$t/build_all.log &
    pids+=($!)
  done
  wait
  for t in $titles; do
    [[ -n ${result[$t]:-} ]] && continue
    result[$t]=$(grep -a -E 'SELF-CHECK' $here/games/$t/build_all.log | tail -1); [[ -n ${result[$t]} ]] || result[$t]="FAILED (games/$t/build_all.log)"
  done
else
  # 1. the C, N titles at a time: missing (first build) or stale
  gen() {
    local t=$1 g=$here/games/$1
    if own_gen $t; then                       # its own generator: it decides what is stale
      local s=$SECONDS; print "== $t: generating C (tools/generate.sh)"
      PS_JOBS=1 $g/tools/generate.sh ${rom[$t]} > $g/build_all.log 2>&1 && print "   $t: C ready ($(( SECONDS - s )) s)" || { print "   $t: generation FAILED (games/$t/build_all.log)"; return 1; }
    elif [[ ! -d $g/src/recomp || -z "$(ls $g/src/recomp 2>/dev/null)" ]] ||
       $py -c "import sys; sys.argv = ['x']; sys.path.insert(0, '$here/engine/tools'); import sidebyside; sys.exit(0 if sidebyside.generated_stale('$g') else 1)"; then
      local s=$SECONDS; print "== $t: generating C"
      $py $here/engine/tools/recompiler/generate.py ${rom[$t]} -o $g/src/recomp -c $g/recomp.json > $g/build_all.log 2>&1 && print "   $t: C generated ($(( SECONDS - s )) s)" || print "   $t: generation FAILED (games/$t/build_all.log)"
    fi
  }
  running=0
  for t in $titles; do
    [[ -n ${result[$t]:-} ]] && continue
    [[ -n ${rom[$t]} ]] || { result[$t]="no ROM"; continue; }
    gen $t &
    (( ++running >= jobs )) && { wait; running=0; }
  done
  wait
  # the Z80 sound drivers, one title at a time (a captured one builds the port first): recomp.sh makes
  # them on --check; without them a Z80-driven game is silent (engine/tools/z80_driver.sh)
  for t in $titles; do
    [[ -n ${rom[$t]} && -f $here/games/$t/audio/driver.json ]] && ! own_gen $t || continue
    PS_JOBS=$jobs $here/engine/tools/z80_driver.sh ${rom[$t]} $here/games/$t >> $here/games/$t/build_all.log 2>&1 \
      || print "   $t: Z80 driver FAILED (games/$t/build_all.log)"
  done
  # 2. compile each with all N cores: a bar from ninja's [done/total], errors as they come
  bar() {   # bar TITLE LOG: ninja's output in, one updating line out
    local line n m w=30 f e=""
    while IFS= read -r line; do
      print -r -- $line >> $2
      if [[ $line =~ '^\[([0-9]+)/([0-9]+)\]' ]]; then
        n=$match[1]; m=$match[2]; f=$(( n * w / m ))
        [[ -t 1 ]] && printf '\r  %-24s [%s%s] %3d%%  %d/%d ' $1 ${(l:f::#:)e} ${(l:w-f::.:)e} $(( n * 100 / m )) $n $m
      elif [[ $line == *error:* || $line == FAILED:* ]]; then printf '\n  %s\n' $line
      fi
    done
    if [[ -t 1 ]]; then printf '\r%80s\r' ''; fi   # (an && here made the bar fail without a terminal)
  }
  for t in $titles; do
    [[ -n ${result[$t]:-} ]] && continue
    g=$here/games/$t; s=$SECONDS
    print "== $t: compiling (-j $jobs)"
    if cmake -S $g -B $g/build -G Ninja -DCMAKE_BUILD_TYPE=Release >> $g/build_all.log 2>&1 &&
       { ninja -C $g/build -j $jobs 2>&1; print "ninja-exit $?"; } | bar $t $g/build_all.log && [[ $(tail -1 $g/build_all.log) == 'ninja-exit 0' ]]
    then result[$t]="OK ($(( SECONDS - s )) s)"; print "   $t: OK ($(( SECONDS - s )) s)"
    else result[$t]="FAILED (games/$t/build_all.log)"; print "   $t: FAILED"; fi
  done
fi
typeset -A rt
if (( roundtrip )); then   # the ROM rebuilt from the generated decoding, compared with the original
  command -v ${M68K_AS:-m68k-elf-as} >/dev/null || print -u2 "--roundtrip needs m68k-elf-as (brew install m68k-elf-binutils)"
  for t in $titles; do
    [[ -n ${rom[$t]} && ${result[$t]:-} != *FAILED* ]] && ! own_gen $t || continue
    line=$(PS_ROMS=${rom[$t]:h} $py $here/engine/tools/roundtrip.py $t --e2e 2>&1 | grep -a 'e2e:')
    case $line in
      *IDENTICAL*) rt[$t]="ROM identical (sha1 ${${line#*sha1 }%% *})" ;;
      *differs*) rt[$t]="ROM DIFFERS (games/$t/build/roundtrip.s)"; result[$t]="${result[$t]:-} - round trip FAILED" ;;
      *) rt[$t]="not run" ;;
    esac
    print "   $t: ${rt[$t]}"
  done
fi
typeset -A cov
if (( coverage )); then   # kpi.py's table: title, conv, exec, A cov%, R reach%, ...
  print "\nmeasuring coverage (kpi.py)..."
  ct=(); for t in $titles; do own_gen $t || ct+=($t); done   # kpi.py: the Mega Drive recompiler's titles
  for line in ${(f)"$(PS_ROMS=$here/../roms $py $here/engine/tools/kpi.py --no-static $ct 2>/dev/null)"}; do
    f=(${=line}); t=$f[1]; [[ -n ${rom[$t]:-} && $f[4] == [0-9]* ]] || continue
    a=$f[4] r=$f[5] last=$here/games/$t/build/coverage_last.txt d=""
    if [[ -f $last ]]; then
      p=($(<$last)); d=" ($(printf '%+.2f' $(( r - p[1] ))) / $(printf '%+.2f' $(( a - p[2] ))) since ${p[3]})"
    fi
    mkdir -p ${last:h}; print "$r $a $(date +%m-%d_%H:%M)" > $last
    cov[$t]="R $r% A $a%$d"
  done
fi
hdr="| title | result |"; sep="|---|---|"
(( roundtrip )) && { hdr+=" round trip |"; sep+="---|"; }
(( coverage )) && { hdr+=" coverage (R reachable / A all code) |"; sep+="---|"; }
print "\n$hdr\n$sep"
for t in $titles; do
  row="| $t | ${result[$t]:-not built} |"
  (( roundtrip )) && row+=" ${rt[$t]:-not run} |"
  (( coverage )) && row+=" ${cov[$t]:-not measured} |"
  print -r -- $row
done
print "\n$#titles titles, $(( SECONDS - t0 )) s, $jobs cores"
ok=0; [[ -z ${(M)${(v)result}:#*FAILED*} ]] || ok=1
(( play && ok == 0 )) && exec $here/play.sh $titles[1]
exit $ok
