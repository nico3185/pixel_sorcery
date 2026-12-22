#!/bin/zsh
# generate.sh ROM.ngc: SHP's generated C (engine/tools/ngpc/t9_generate.py: TLCS-900/H -> C) from the
# player's own cartridge dump, into src/recomp (gitignored: derived from the ROM),
# and the list of converted instructions into build/converted.txt (engine/tools/kpi.py's side "converted").
# Nothing is redone while src/recomp/.stamp names this ROM and is newer than it, recomp.json and the NGPC recompiler's sources.
# build_all.sh, play.sh and the build app run it before compiling (a title with its own generator, as SHCD).
set -e; setopt pipefail
g=${0:A:h:h}; root=${g:h:h}; py=$root/engine/.venv/bin/python; [[ -x $py ]] || py=python3
rom=${1:?usage: generate.sh ROM.ngc}; rom=${rom:A}
[[ -f $rom ]] || { print -u2 "no ROM '$rom'"; exit 2; }
out=$g/src/recomp; stamp=$out/.stamp
if [[ -f $stamp && $(<$stamp) == $rom && -n "$(print $out/*.c(N))" && -f $g/build/converted.txt ]] && \
   [[ -z $(find $rom $g/recomp.json $root/engine/tools/ngpc/*.py -newer $stamp) ]]; then
  print "SHP: generated C up to date"; exit 0
fi
print "SHP: generating C"
mkdir -p $out; rm -f $out/*.c(N) $out/*.h(N)
mkdir -p $g/build
$py $root/engine/tools/ngpc/t9_generate.py $rom -o $out -c $g/recomp.json --list $g/build/converted.txt
print -r -- $rom > $stamp
