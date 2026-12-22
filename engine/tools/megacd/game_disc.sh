#!/bin/zsh
# game_disc.sh GAME [OUTDIR]: one game of the Mega CD compilation, built on its own - its images (relocated,
# one per zone or act) and its own small disc that boots straight into it (no menu). GAME: sh1, sh2,
# sh3, shk, shbs, sh3k.
#
# Each game is a cache entry (cache.py, build/cache): its key covers everything that shapes the images - the
# ROM(s), the megacd tools, the relocator and analyzer, the game's recordings and sessions (playthroughs are its
# evidence), its recomp.json and the tracer binary. A hit copies the images back in seconds; ultimate_sh.sh
# assembles the compilation from these, so a change to one game rebuilds that game only. NOCACHE=1: build anyway.
#
# Output: OUTDIR (default build/megacd/GAME)/img/<p>.* (the images, build_disc.py's --game/--image prefixes),
# OUTDIR/img/args (those arguments), OUTDIR/GAME.iso + GAME.cue (the one-game disc; its security block from
# the SHCD disc COMPILATION_DISC, default: the one make finds). Play:
#   GENRECOMP_REGION=1 games/sh1/build-trace/genrecomp_build/genrecomp_ref build/megacd/GAME/GAME.cue
# A+B+C+Start does nothing useful on a one-game disc (it returns to a menu the disc does not hold).
set -eu; setopt pipefail
here=${0:A:h}; root=${here:h:h:h}; py=$root/engine/.venv/bin/python
game=${1:?usage: game_disc.sh GAME [OUTDIR]}
out=${2:-$root/build/megacd/$game}; out=${out:A}; img=$out/img
R=${ROMS_DIR:-$root/../roms}
case $game in
  sh1)     roms=($R/sh1.bin); gdirs=(sh1); p=s1 own=(sh1_disc.sh) ;;
  sh2)     roms=($R/sh2.bin); gdirs=(sh2); p=s2 own=(sh2_disc.sh) ;;
  sh3)     roms=($R/sh3.bin); gdirs=(sh3); p=s3 own=(sh3_disc.sh) ;;
  shk)      roms=($R/shk.bin); gdirs=(shk); p=sk own=(s3engine_disc.sh shk_disc.sh) ;;
  shbs) roms=($R/shk.bin $R/sh1.bin $R/shk_sh1.bin); gdirs=(shk shk1); p=bs own=(s3engine_disc.sh shk_disc.sh) ;;
  sh3k)    roms=($R/sh3k.bin); gdirs=(sh3k); p=k3 own=(s3engine_disc.sh) ;;
  *) print -u2 "unknown game $game (sh1 sh2 sh3 shk shbs sh3k)"; exit 2 ;;
esac
for r in $roms; do [[ -f $r ]] || { print -u2 "$game: no $r"; exit 1; }; done

# the cache key: what shapes the images
kargs=()
for r in $roms; do kargs+=(-f $r); done
# what shapes a game's images: its scripts, the relocator, packer and bank planners, the image helpers and stubs -
# not the disc's own boot, menu or checks (ip.s, build_disc.py, menu*, *_check*, ...: changing those rebuilds no game)
for f in games code_refs.py objguard.py overlay_wrap.py plc.py relocate.py swap.s thunk.s z80plan_ram.py z80plan_s3.py \
         zonepack.py $own; do
  kargs+=(-f $here/$f); done
kargs+=(-f $root/engine/tools/recompiler)
for gd in $gdirs; do
  kargs+=(-f $root/games/$gd/recomp.json -f $root/games/$gd/recordings -f $root/games/$gd/sessions)
  t=$root/games/$gd/build-trace/genrecomp_build/genrecomp_trace; [[ -x $t ]] && kargs+=(-f $t)
  for t in $root/build/coverage/teleport/$gd/*-[0-3].tele(N); do kargs+=(-f $t); done   # its teleport runs (sh3_disc.sh)
done
key=$($py $here/cache.py key $kargs -s game=$game)
mkdir -p $out
if $py $here/cache.py get $key $img 2>/dev/null; then
  print "$game: images from the cache (${key[1,12]})"
else
  print "$game: building its images (cache key ${key[1,12]})"
  work=$out/work; rm -rf "${work:?}"; mkdir -p $work $img
  case $game in
    sh1)    # evidence (level select items 0-19, the owner's sessions and plays, the level-select starts),
      g=$root/games/sh1   # the BuildSprites helper, one image per zone (sh1_disc.sh)
      ninja -C $g/build-trace >/dev/null; tr=$g/build-trace/genrecomp_build/genrecomp_trace; rom=$roms[1]
      jumps=(); for t in $(seq 1300 250 5800); do jumps+=(--press $t:C:10); done
      run() { d=$work/ev/item$1; mkdir -p $d
        PS_ROMUSE=$d PS_ROMUSE_FROM=60 PS_PTRS=$d/ptrs.txt PS_POKE=FFE0=01@750,FF83=$(printf %02X $1)@900 \
          $tr --headless --frames 6000 --press 800:A+START:20 --press 1000:START --press 1150:RIGHT:4800 $jumps \
          --trace-out /dev/null $rom >/dev/null 2>&1; }
      for i in $(seq 0 19); do run $i & if (( (i + 1) % 4 == 0 )); then wait; fi; done; wait
      for q in $g/sessions/*.polls(N) $g/recordings/play-*.polls(N) $g/recordings/start-*.polls(N); do
        d=$work/ev/rec-$(basename $q .polls); mkdir -p $d; n=$(wc -l < $q)
        PS_ROMUSE=$d PS_ROMUSE_FROM=60 PS_PTRS=$d/ptrs.txt PS_POLL_REPLAY=$q \
          $tr --headless --frames $((n * 2 + 600)) --trace-out /dev/null $rom >/dev/null 2>&1 &
      done; wait
      cat $work/ev/*/ptrs.txt | sort -u > $work/ptrs.txt
      m68k-elf-as -m68000 -o $work/bs.o $here/games/sh1_buildsprites.s
      m68k-elf-ld -Ttext=0x23E000 --oformat=binary -o $work/s1_bs.bin $work/bs.o
      ROM=$rom $here/sh1_disc.sh $work $work/s1 | tail -1
      print -rl -- --game 1:@/s1.front --image 13:@/s1.zone1 --image 14:@/s1.zone2 --image 15:@/s1.zone3 \
        --image 16:@/s1.zone4 --image 17:@/s1.zone5 --image 18:@/s1.zone6 > $work/s1.args ;;
    sh2) ROM=$roms[1] $here/sh2_disc.sh $work/s2 | tail -1 | cut -c1-100 ;;
    sh3) ROM=$roms[1] $here/sh3_disc.sh $work/s3 | tail -1 | cut -c1-100 ;;
    shk)  ROM=$roms[1] $here/s3engine_disc.sh shk $work/sk | tail -1
            print -rl -- --game 4:@/sk.front --image 11:@/sk.zone1 > $work/sk.args ;;
    shbs) ROM=$roms[1] ROM1=$roms[2] EVROM=$roms[3] $here/s3engine_disc.sh shbs $work/bs | tail -1
            print -rl -- --game 5:@/bs.front > $work/bs.args ;;
    sh3k) ROM=$roms[1] $here/s3engine_disc.sh sh3k $work/k3 | tail -1
            print -rl -- --game 7:@/k3.front --image 12:@/k3.zone1 > $work/k3.args ;;
  esac
  [[ -f $work/$p.args ]] || { print -u2 "$game: its images did not build (see above)"; exit 1; }
  # the images, with their prefixes made relative (@/ = this img folder) so the entry works from anywhere
  rm -rf "${img:?}"; mkdir -p $img
  for a in ${(f)"$(< $work/$p.args)"}; do
    [[ $a == *:* && $a != --* ]] || continue; pre=${a#*:}; b=${pre:t}
    [[ -f $work/$b.trapcart.md ]] || { print -u2 "$game: image $b did not build"; exit 1; }
    cp $work/$b.trapcart.md $img/
  done
  sed -E "s#:[^:]*/($p\.[^/]*)\$#:@/\1#" $work/$p.args > $img/args
  $py $here/cache.py put $key $img
fi

# the one-game disc
scd=${COMPILATION_DISC:-$(python3 $here/find_disc.py $R US 2>/dev/null | head -1)}
if [[ -n $scd && -f $scd ]]; then
  args=(); for a in ${(f)"$(< $img/args)"}; do args+=(${a//@\//$img/}); done
  $py $here/build_disc.py $scd $out/$game.iso --region U $args | tail -1
  [[ -f $out/$game.cue ]] || printf 'FILE "%s.iso" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n' $game > $out/$game.cue   # data only
  print "$game: $out/$game.cue"
else
  print "$game: images ready in $img (no SHCD disc for the security block: COMPILATION_DISC=... for its own disc)"
fi
