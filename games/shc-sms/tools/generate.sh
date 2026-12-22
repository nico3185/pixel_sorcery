#!/bin/zsh
# generate.sh ROM.sms: SHC-SMS's generated C (engine/tools/sms/sms_generate.py: Z80 -> C, bank-aware) from the
# player's own cartridge dump, into src/recomp (gitignored: derived from the ROM),
# and the list of converted instructions into build/converted.txt (engine/tools/kpi.py's side "converted").
# Nothing is redone while src/recomp/.stamp names this ROM and is newer than it, recomp.json and the Master System recompiler's sources.
# build_all.sh, play.sh and the build app run it before compiling (a title with its own generator).
set -e; setopt pipefail
g=${0:A:h:h}; root=${g:h:h}; py=$root/engine/.venv/bin/python; [[ -x $py ]] || py=python3
rom=${1:?usage: generate.sh ROM.sms}; rom=${rom:A}
[[ -f $rom ]] || { print -u2 "no ROM '$rom'"; exit 2; }
out=$g/src/recomp; stamp=$out/.stamp
if [[ -f $stamp && $(<$stamp) == $rom && -n "$(print $out/*.c(N))" && -f $g/build/converted.txt ]] && \
   [[ -z $(find $rom $g/recomp.json $root/engine/tools/sms/*.py $root/engine/tools/z80recomp/z80recomp.py -newer $stamp) ]]; then
  print "SHC-SMS: generated C up to date"; exit 0
fi
print "SHC-SMS: generating C"
mkdir -p $out; rm -f $out/*.c(N)
mkdir -p $g/build
$py $root/engine/tools/sms/sms_generate.py --rom $rom --recomp $g/recomp.json -o $out/sms_code.c --listing $g/build/converted.txt
print -r -- $rom > $stamp
