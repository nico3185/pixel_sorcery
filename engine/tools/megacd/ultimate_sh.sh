#!/bin/zsh
# ultimate_sh.sh DISC.cue MENU.png [OUTDIR]: the compilation Mega CD disc of the sh titles.
# For your own use only: the disc holds code and data from your games - never share it.
#
# Inputs, all yours (nothing of them goes into the repository):
#   DISC.cue     your SHCD disc - its data track is the disc's base, and its region the disc's: Japan
#                (NTSC, 60 Hz, the Japanese BIOS) or Europe (PAL, 50 Hz: every game runs and sounds at 50 Hz)
#                (files, security block) and its audio tracks are the disc's audio tracks
#   MENU.png     (used with MENU_COMPOSE=0 only: by default menu_compose.py builds the screen from the games' own graphics) the game-select picture, or MENU.bin already converted by menu_art.py (4x2 cards; MENU_UNFRAME=x0,y0,x1,y1 removes a
#                highlight baked into the picture, default 92,176,432,504); "-" draws a plain one (menu_default.py)
#   ROM          sh1 (REV00), default ../roms/sh1.bin
#   ROM2         sh2 (REV01), default ../roms/sh2.bin (card 2: title, level select, one image per zone - 0.7.2, in progress)
#   ROM3         sh3 (USA), default ../roms/sh3.bin (card 3: every zone - 0.7.3, in progress)
#   ROM4         shk, default ../roms/shk.bin (card 4: title to its first act)
#   ROM5         shk + sh1 (lock-on dump, evidence only), default ../roms/shk_sh1.bin
#                (card 5: shbs; the disc image is shk's code with sh1's header, from
#                ROM, where shk reads the locked-on cartridge)
#   ROM7         sh3k (lock-on dump), default ../roms/sh3k.bin (card 7: its first act)
# Steps: each game's images from its own cached build (game_disc.sh: a game rebuilds only when its inputs
# change), menu art, disc (build_disc.py). Output: OUTDIR/ultimate.iso +
# ultimate.cue (about 7 minutes; default ~/Library/Application Support/PixelSorcery/megacd/ultimate).
# Play: games/sh1/build-trace/genrecomp_build/genrecomp_ref OUTDIR/ultimate.cue
set -eu
root=${0:A:h}/../../..
here=${0:A:h}
[[ $# -ge 2 ]] || { sed -n 2,16p $0; exit 2; }
scd=${1:A}; pic=$2; [[ $pic == - ]] || pic=${pic:A}
# the region of the base disc (its boot sector's security code, as the player reads it): $A1 Japan, $64 Europe
region=$(python3 -c "
import sys; sys.path.insert(0, '$here'); import build_disc as b
d = b.read_data(sys.argv[1], 0x800); print({0xA1: 'J', 0x64: 'E'}.get(d[0x20B], 'U'))" $scd)
gregion=${${${region/J/3}/E/2}/U/1}
out=${3:-$HOME/Library/Application Support/PixelSorcery/megacd/ultimate}
rom=${ROM:-$root/../roms/sh1.bin}
py=$root/engine/.venv/bin/python
mkdir -p $out; work=$out/work; rm -rf $work; mkdir -p $work
g=$root/games/sh1
cmake -S $g -B $g/build-trace -G Ninja -DCMAKE_BUILD_TYPE=Release -DPS_TRACE=ON >/dev/null 2>&1 || true
ninja -C $g/build-trace >/dev/null
tr=$g/build-trace/genrecomp_build/genrecomp_trace

print "1/5 the games' images: each game's own build (game_disc.sh: cached - a game rebuilds only when its inputs change)"
typeset -A img
failed=()
for gm r in sh1 $rom sh2 ${ROM2:-$root/../roms/sh2.bin} sh3 ${ROM3:-$root/../roms/sh3.bin} \
            shk ${ROM4:-$root/../roms/shk.bin} shbs ${ROM5:-$root/../roms/shk_sh1.bin} \
            sh3k ${ROM7:-$root/../roms/sh3k.bin}; do
  [[ -f $r ]] || continue
  if COMPILATION_DISC=$scd $here/game_disc.sh $gm >/dev/null 2>$work/$gm.log && [[ -f $root/build/megacd/$gm/img/args ]]; then
    img[$gm]=$root/build/megacd/$gm/img; print "  $gm: images ready"
  else print -u2 "  $gm: did not build (see $work/$gm.log)"; failed+=($gm); fi
done
args_of() {  # a game's --game/--image arguments, its images' folder for @/
  local a; for a in ${(f)"$(< $img[$1]/args)"}; do print -r -- ${a//@\//$img[$1]/}; done; }
s1=(); s2=(); s3=(); sk=(); bs=(); k3=()
[[ -n ${img[sh1]:-} ]] && s1=(${(f)"$(args_of sh1)"})
[[ -n ${img[sh2]:-} ]] && s2=(${(f)"$(args_of sh2)"})
[[ -n ${img[sh3]:-} ]] && s3=(${(f)"$(args_of sh3)"})
[[ -n ${img[shk]:-} ]] && sk=(${(f)"$(args_of shk)"})
[[ -n ${img[shbs]:-} ]] && bs=(${(f)"$(args_of shbs)"})
[[ -n ${img[sh3k]:-} ]] && k3=(${(f)"$(args_of sh3k)"})
(( ${#s1} )) || { print -u2 "SH1 did not build: the menu's base game"; exit 1; }

print "4/5 menu art"
compose=0
if [[ ${MENU_COMPOSE:-1} != 0 && -f ${rom:h}/sh1.bin && -f ${rom:h}/sh2.bin ]]; then   # only the games' own graphics
  compose=1; print "  (made once the games are built: only their cards)"   # menu_compose.py, below
elif [[ $pic == - ]]; then $py $here/menu_default.py $work/menu.png && $py $here/menu_art.py $work/menu.png $work/menu_art.bin
elif [[ $pic == *.bin ]]; then cp $pic $work/menu_art.bin    # an already converted menu (menu_art.py's output)
else                                                         # each card's picture: that game, as you play it (MENU_SHOTS=0: the picture as it is)
  shots=$pic; [[ ${MENU_SHOTS:-1} != 0 ]] && $py $here/menu_shots.py $pic $work/menu_shots.png ${rom:h} $scd && shots=$work/menu_shots.png
  $py $here/menu_art.py $shots $work/menu_art.bin --unframe ${MENU_UNFRAME:-92,176,432,504}; fi

print "5/5 the disc"
have() { for x in "$@"; do [[ $x == *:* && $x != --* ]] && { [[ -f ${x#*:}.trapcart.md ]] || return 1; }; done; return 0; }
for v in s1 s2 s3 sk k3 bs; do eval "a=(\${$v[@]:-})"; (( ${#a} )) && ! have $a && { print -u2 "  card left out ($v): its images did not build"; eval "$v=()"; }; done
if (( compose )); then                                       # the menu: a card for each game this disc holds
  cards=1; for v n in s2 2 s3 3 sk 4 bs 5 k3 7; do eval "a=(\${$v[@]:-})"; (( ${#a} )) && cards+=,$n; done; cards+=,8
  $py $here/menu_compose.py ${rom:h} $scd $work/menu_art.bin --cards $cards | tail -1   # Green Hill's parallax, SH2's boxes
fi                                                           # and font, the title screens
# the PixelSorcery splash before the menu (3 s): the repository's icon turning in, Sonic rolling bottom-right
# (his frames and colours from the SH1 ROM); SPLASH=0 leaves it out
spl=(); if [[ ${SPLASH:-1} != 0 ]] && $py $here/splash.py $root/img/sorpix.png $rom $work/splash.bin >/dev/null; then spl=(--splash $work/splash.bin); fi
$py $here/build_disc.py $scd $out/ultimate.iso --region $region --menu $work/menu_art.bin $spl \
  $s1 $s2 $s3 $sk $bs $k3 --scd $scd | tail -2
[[ $region == E ]] && hz=50 || hz=60
if (( ${#failed} )); then print -u2 "FAILED: ${(j:, :)failed} did not build (see $work/*.log); the disc lacks them"; exit 1; fi
print "play ($region, $hz Hz): GENRECOMP_REGION=$gregion $g/build-trace/genrecomp_build/genrecomp_ref '$out/ultimate.cue'"
