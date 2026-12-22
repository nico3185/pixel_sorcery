#!/bin/zsh
# robust_other.sh TITLE... — robust.sh for the titles on other consoles (kpi.py OTHER): every recording replayed on
# the reference player and on the port, compared at every poll by the console's self-check (Neo Geo Pocket Color:
# engine/tools/ngpc/selfcheck.py, ngp_ref against <title>_oracle; Master System: engine/tools/sms/selfcheck.py,
# sms_ref against <title>_oracle). Recordings: games/TITLE/sessions/*.polls (with their .flash/.lang, read by both
# sides), games/TITLE/recordings/*.polls and the pad scripts games/TITLE/pads/*.txt (their frames: a "# frames N"
# line, else 3000). Report: one line per title in $ROBUST_REPORT (the robust.sh table), details on stdout.
# Nothing is compiled mixed here (these ports have no interpreter hand-over to test) and no entry point is added:
# a recording that runs code the generator never saw is seeded with ngp_seeds.py / sms_seeds.py, by hand.
set -u
root=${0:A:h:h:h}; py=$root/engine/.venv/bin/python; [[ -x $py ]] || py=python3
roms=${PS_ROMS:-$root/../roms}
for t in "$@"; do
  g=$root/games/$t
  rom=$roms/$(python3 -c "import json,sys; print(json.load(open(sys.argv[1]))['rom'])" $g/sidebyside.json)
  case $t in
    shp) chk=$root/engine/tools/ngpc/selfcheck.py; ref=$root/build-ngpc/ngp_ref
                 if [[ ! -x $ref ]]; then
                   [[ -f $root/build-ngpc/build.ninja ]] || cmake -S $root/engine/ngpc -B $root/build-ngpc -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
                   cmake --build $root/build-ngpc --target ngp_ref >/dev/null
                 fi ;;
    shc-sms)  chk=$root/engine/tools/sms/selfcheck.py; ref=$g/build/sms_build/sms_ref ;;
    *) print -u2 "robust_other.sh: $t is not on another console (robust.sh)"; continue ;;
  esac
  port=$g/build/${t}_oracle
  [[ -x $g/tools/generate.sh ]] && $g/tools/generate.sh $rom >/dev/null
  [[ -f $g/build/build.ninja ]] || cmake -S $g -B $g/build -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build $g/build >/dev/null || { print -u2 "$t: build failed"; continue; }
  recs=($g/sessions/*.polls(N) $g/recordings/*.polls(N) $g/pads/*.txt(N))
  n=0; ok=0; open=()
  for r in $recs; do
    if [[ $r == *.txt ]]; then f=$(sed -n 's/^# frames \([0-9]*\).*/\1/p' $r | head -1); f=${f:-3000}
    else f=$(wc -l < $r | tr -d ' '); fi
    res=$($py $chk --ref $ref --port $port --rom $rom --frames $f --pads ${r:A} 2>&1 | tail -1)
    n=$((n + 1)); print "$t ${r:t}: $res"
    [[ $res == MATCH* ]] && ok=$((ok + 1)) || open+=("${r:t}")
  done
  line="| $t | $n | $ok/$n | - | 0 | ${${(j:, :)open}:-none} |"
  print $line
  [[ -n ${ROBUST_REPORT:-} ]] && print "# robust_other.sh $(date '+%Y-%m-%d %H:%M')\n\n$line" > $ROBUST_REPORT
done
