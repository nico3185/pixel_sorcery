#!/bin/zsh
# s3engine_disc.sh GAME OUTPREFIX: a SH3-engine game (GAME = sh3 | shk) relocated for the
# Mega CD compilation disc as two images: the front end (OUTPREFIX.front, loaded as the card's
# game) and its first zone (OUTPREFIX.zone1, an --image group). build_disc.py arguments are
# printed at the end.
#
# Evidence (tracer, three readers: PS_ROMUSE_CPUONLY code + 68K reads, DMAONLY DMA sources,
# Z80ONLY the sound driver's bank reads): runs through the title (START presses, per game: more
# presses pause the game), randomised play, and long straight runs past the act's art switch.
# Layout:
#   word RAM $200000-$200400  free (SH3's save RAM writes land at $200001+, odd bytes)
#   $200600  DMA queue helper (games/dmaqueue_map.s, queue at $FFFB00)   $200500  image descriptor
#   $200510  switch thunk + stub (thunk.s, swap.s), up to $F0 bytes       $200800+ code/data
#   the Z80's banks in word RAM windows $44-$47; program-RAM bank 1 code/data; banks 2/3 the
#   game's DMA'd art window(s), unchanged (art is base + offset)
# Per game: patches (region lock, save-RAM enable, version register NTSC, boot RAM clear count),
# Process_DMA_Queue, the game-mode table, the level-load table, the sound driver (in ROM: bank
# selects patched there; unpacked by the game: patched in Z80 RAM after its loader).
set -eu
root=${0:A:h}/../../..; here=${0:A:h}
game=$1; out=${2:A}
case $game in
  sh3)
    rom=${ROM:-$root/../roms/sh3.bin}; starts=(400 700 1000)
    patches=(314=70024E71 B63C=4E714E714E714E71 6F8=0080 714=3F3F)
    dmaq=1812; mainloop=734; modetab=744; llb=5AB0C
    artfix=(--fixed 100000-120000=0A0000 --fixed 120000-140000=0E0000); rigid=(--rigid 149000-14B400)
    vbl=vec; hbl=vec; nearsz=0x100; gapsz=0x200
    driver=rom:E6000; front=0+4+4C; frontsw=8,C; zone=C+8C; zonesw=0,4,4C; card=3; zgroup=10 ;;
  shk)
    rom=${ROM:-$root/../roms/shk.bin}; starts=(400 700)
    patches=(344=72FF6000014C4E71 C32A=4E714E714E714E71 C342=4E714E714E714E71 C38A=4E714E714E714E71 C3AE=4E714E714E714E71 484=0080 33C=3F3F
             4CEB6=4E714E714E71 41F8=4E714E71 53BE=4E714E71)                # NO WAY's A+B+C: skip its tst.b $0 (the cartridge's
    dmaq=1588; mainloop=4B6; modetab=4C6; llb=91F0C   # first byte, the BIOS's on the disc)
    artfix=(--fixed 100000-120000=0A0000 --fixed 120000-140000=0E0000);   # Knuckles' art whole in bank 3 (art base + frame offset)
    rigid=(--rigid BA100-BDA00 --rigid 166500-166B00 --rigid 18BB00-18C800)
    vbl=584; hbl=FFFFF6                            # vectors point to RAM jump stubs: VBlank's
    driver=ram:12D0:D6:48:B65:33; front=0+4; frontsw=8,C; zone=C+8C; zonesw=0,4; card=4; zgroup=11; ptrtab=98100:30; objtab=952A2:185:1ABB6; kpress=650:DOWN:6
    collacts=(0700) ;;                            # the zone image's act: Mushroom Hill 1 (collision, below)
    # (\$41F8, \$53BE: the title's attract demo never starts - its demos play Mushroom Hill, Flying Battery and Sandopolis,
    # and the disc holds Mushroom Hill 1 alone, which has no room left for the demo's data: the title stays up)
  sh3k)                                       # SHK's code + SH3 locked on ($200000-$3FFFFF)
    rom=${ROM:-$root/../roms/sh3k.bin}; starts=(400 700 1000)
    patches=(344=72006000014C4E71 C32A=4E714E714E714E71 C342=4E714E714E714E71 C38A=4E714E714E714E71 C3AE=4E714E714E714E71 20B63C=4E714E714E714E71 484=0080 33C=3F3F
             41F8=4E714E71 53BE=4E714E71)       # no attract demo, as SHK's: Hydrocity's is not on the disc, Angel Island's hung in its
    dmaq=1588; mainloop=4B6; modetab=4C6; llb=91F0C   # opening (the title left alone for 15 s stopped the disc)
    artfix=(--fixed 100000-120000=0A0000 --fixed 320000-338000=0E0000      # art only DMA reads: banks 2, 3
            --fixed 18BB00-18C800=0F8000 --fixed 2A2900-2A3600=0F8D00 --fixed 383700-387400=0F9A00)
    rigid=(--rigid 367300-367E00)
    vbl=584; hbl=FFFFF6; zwin=47,46,45; nearsz=0x100; gapsz=0x200   # 4 MB: tighter packing
    driver=ram:12D0:D6:48:B65:33; front=0+4+4C; frontsw=8,C; zone=C+8C; zonesw=0,4,4C; card=7; zgroup=12
    zkeys=0.0; plc=9238C; collacts=(0000)
    # the floor code's chunk-offset table (\$F02A: 256 words read pc-relative by chunk id) whole: the runs read ids
    # below \$6B only, its last 128 words were a hole other data filled, and Angel Island's higher chunks read an odd
    # address - an address error, whose vector is the BIOS slot the switch stub sits in (the disc hung at read 1888)
    xforce=(--force F02A-F22A) ;;   # Angel Island 1: collision whole (below; the floor code read an odd address)                                  # the zone image: Angel Island 1's own reads (zkeys, below)
  shbs)                                    # SH1 + SHK: SHBS (SHK's code alone)
    rom=${ROM:-$root/../roms/shk.bin}; s1=${ROM1:-$root/../roms/sh1.bin}; gdir=shk
    evrom=${EVROM:-$root/../roms/shk_sh1.bin}; nopoke=1   # lives/timer RAM differ in SHBS
    starts=(400 700); extra=(--press 1000:A+B+C:30 --press 1300:START); goafter=1500
    lockhdr=$s1                                   # the locked-on cartridge's header, at $200100
    patches=(344=7801600000D04E71 C32A=4E714E714E714E71 C342=4E714E714E714E71 C38A=4E714E714E714E71 C3AE=4E714E714E714E71 484=0080 33C=3F3F
             4CEB6=4E714E714E71)                # NO WAY's A+B+C: skip its tst.b $0 (the cartridge's
    dmaq=1588; mainloop=4B6; modetab=4C6; llb=91F0C   # first byte, the BIOS's on the disc)
    artfix=(--fixed 100000-120000=0A0000); rigid=(--rigid BA100-BDA00 --rigid 166500-166B00 --rigid 18BB00-18C800)
    vbl=584; hbl=FFFFF6
    driver=ram:12D0:D6:48:B65:33; front=0+2C+34+38+48; frontsw=; zone=; zonesw=; card=5; zgroup= ;;
  *) print -u2 "unknown game $game"; exit 2 ;;
esac
nopoke=${nopoke:-0}                               # only SHBS sets it (its lives/timer RAM differ)
zwin=${zwin:-47,46,45,44}                         # word RAM windows for the sound driver's banks
nearsz=${nearsz:-0x200}; gapsz=${gapsz:-0x800}     # table margin, data merge gap (zonepack.py)
py=$root/engine/.venv/bin/python; g=$root/games/${gdir:-$game}   # project (recomp.json, tracer)
evrom=${evrom:-$rom}                              # evidence ROM (SHBS: the lock-on dump)
romsize=$(python3 -c "import os;print(hex(os.path.getsize('$rom')))")
work=${out:h}/${game}work; rm -rf $work; mkdir -p $work/cpu $work/dma $work/z80 $work/zcpu $work/zdma
ninja -C $g/build-trace >/dev/null
tr=$g/build-trace/genrecomp_build/genrecomp_trace
title=(); for t in $starts; do title+=(--press $t:START); done
title+=(${extra[@]:-})                            # per game: more title presses (SHBS's A+B+C)
go=$(( ${goafter:-$(( ${starts[-1]} + 1000 ))} ))  # play starts after the title and the level load
inputs() { i=$1; pr=($title --press $go:RIGHT:$((10000 + i * 300)))
  (( i % 2 == 0 )) && pr+=(--press $((go + 900 + i * 50)):START --press $((go + 1100 + i * 50)):START)   # pause, resume
  t=$((go + 100)); k=$((i * 7919 + 1)); while [ $t -lt 13000 ]; do k=$(( (k * 1103515245 + 12345) % 2147483648 )); r=$(( k % 100 ))
    if [ $r -lt 50 ]; then pr+=(--press $t:C:$((6 + r % 14))); t=$((t + 60 + r * 3))
    elif [ $r -lt 62 ]; then pr+=(--press $t:DOWN:30 --press $((t + 8)):C:4 --press $((t + 16)):C:4); t=$((t + 110))
    elif [ $r -lt 70 ]; then pr+=(--press $t:LEFT:$((60 + r * 3))); t=$((t + 120 + r * 3))
    else t=$((t + 90)); fi; done
  pk=""; for f in $(seq $go 600 13000); do (( nopoke )) || pk="$pk,FE12=09@$f"; done; echo ${pk#,}; }
# a reader's environment: cpu / dma / z80 keyed by game mode ($FFF600); zcpu / zdma by zone/act ($FFFE10) while a
# level runs - for a zone image named by its acts (zkeys=Z.A): keyed by game mode, every zone the runs reach was
# level mode $0C, and SH3K' Angel Island image asked 432 KB for 328 KB of room
kenv() { case $1 in zcpu|zdma) print "PS_ROMUSE_${(U)1#z}ONLY=1 PS_ROMUSE_KEY=FFFE10 PS_ROMUSE_LEVEL=1" ;;
                    *) print "PS_ROMUSE_${(U)1}ONLY=1 PS_ROMUSE_KEY=FFF600" ;; esac; }
zkeys=${zkeys:-}
cap() { kind=$1; i=$2; d=$work/$kind/r$i; mkdir -p $d; inputs $i >/dev/null; pk=$(inputs $i)
  env ${=$(kenv $kind)} PS_ROMUSE=$d PS_PTRS=$d/ptrs.txt PS_POKE=$pk \
    $tr --headless --frames 13000 $pr --trace-out /dev/null $evrom >/dev/null 2>&1; }
offs=(0 400 800 1200 15 37 61 90)                 # start offsets: play is chaotic (15 frames
straight() { kind=$1; i=$2; d=$work/$kind/s$i; mkdir -p $d; st=$((go + offs[i + 1]))   # later meet other objects)
  pr=($title --press $st:RIGHT:18000)                                   # objects met at other times
  for t in $(seq $((st + 100 + i * 23)) $((60 + i * 15)) 20000); do pr+=(--press $t:C:$((10 + i * 4))); done
  pk=""; for f in $(seq $go 600 20000); do (( nopoke )) || pk="$pk,FE12=09@$f"; done
  env ${=$(kenv $kind)} PS_ROMUSE=$d PS_PTRS=$d/ptrs.txt PS_POKE=${pk#,} \
    $tr --headless --frames 20000 $pr --trace-out /dev/null $evrom >/dev/null 2>&1; }
print "1/5 evidence"
for i in 0 1 2 3 4 5; do cap cpu $i & done; wait
for i in 0 1 2; do cap dma $i & cap z80 $i & done; wait
for i in 0 1 2 3; do straight cpu $i & straight dma $i & straight z80 $i & done; wait
for i in 4 5 6 7; do straight cpu $i & straight dma $i & done; wait
# the second character (kpress: SHK's title, Down before the second START = Knuckles): the same runs as him - his
# code, art and moves were in no run, and choosing Knuckles hung the disc as Mushroom Hill 1 loaded
kstraight() { kind=$1; i=$2; d=$work/$kind/k$i; mkdir -p $d; st=$((go + offs[i + 1]))
  pr=(--press $kpress $title --press $st:RIGHT:18000)
  for t in $(seq $((st + 100 + i * 23)) $((60 + i * 15)) 20000); do pr+=(--press $t:C:$((10 + i * 4))); done
  pk=""; for f in $(seq $go 600 20000); do (( nopoke )) || pk="$pk,FE12=09@$f"; done
  env ${=$(kenv $kind)} PS_ROMUSE=$d PS_PTRS=$d/ptrs.txt PS_POKE=${pk#,} \
    $tr --headless --frames 20000 $pr --trace-out /dev/null $evrom >/dev/null 2>&1; }
[[ -n ${kpress:-} ]] && { for i in 0 1 2 3; do kstraight cpu $i & kstraight dma $i & kstraight z80 $i & done; wait; }
die() { kind=$1; d=$work/$kind/die; mkdir -p $d                      # deaths and restarts: the timer
  pk="FE12=09@$go"; for f in $(seq $((go + 2000)) 4000 20000); do      # set to 9:59 (time over),
    pk="$pk,FE23=09@$f,FE24=3B@$f,FE12=09@$((f + 10))"; done           # lives kept up
  env ${=$(kenv $kind)} PS_ROMUSE=$d PS_PTRS=$d/ptrs.txt PS_POKE=$pk \
    $tr --headless --frames 20000 $title --press $go:RIGHT:18000 --trace-out /dev/null $evrom >/dev/null 2>&1; }
(( nopoke )) || { die cpu & die dma & die z80 & wait }
# the title left alone: the whole intro, the title and its first attract demo (every other run presses START, so the
# intro's compressed art was read only in part - SHK's Kosinski stream at \$D0E14 runs to \$D149F, the image had it
# to \$D1100 and the rest was other data: the intro decompressed garbage over RAM and the disc froze after SEGA)
idle() { kind=$1; d=$work/$kind/idle; mkdir -p $d
  env ${=$(kenv $kind)} PS_ROMUSE=$d PS_PTRS=$d/ptrs.txt \
    $tr --headless --frames 4500 ${extra[@]:-} --trace-out /dev/null $evrom >/dev/null 2>&1; }   # to the first demo's end
idle cpu & idle dma & idle z80 & wait
if [[ -n $zkeys ]]; then                          # the same level runs keyed by zone/act, for the zone image
  for i in 0 1 2 3 4 5; do cap zcpu $i & done; wait
  for i in 0 1 2; do cap zdma $i & done; wait
  for i in 0 1 2 3; do straight zcpu $i & straight zdma $i & done; wait
  for i in 4 5 6 7; do straight zcpu $i & straight zdma $i & done; wait
  [[ -n ${kpress:-} ]] && { for i in 0 1 2 3; do kstraight zcpu $i & kstraight zdma $i & done; wait; }
  (( nopoke )) || { die zcpu & die zdma & wait }
fi
# the owner's own plays (session_split.py's pieces of his compilation-disc sessions, games/<g>/recordings/play-*):
# what he chose and where he went on the disc - no test run covers it all
pg=$g; [[ $game == shbs ]] && pg=$root/games/shk1
plays=($pg/recordings/play-*.polls(N))   # not his cartridge sessions (games/shk/sessions): they go past Mushroom Hill 1
                                         # and this evidence is by game mode - 6 KB more than the level image holds
# a play started in a level by a RAM poke (play_levels: .poke, FFFE10=zone/act) counts only when that act is the
# zone image's (collacts): his Lava Reef 1 play put Lava Reef's code in Mushroom Hill 1's image and it no longer fit
if [[ -n ${collacts:-} ]]; then
  keep_=(); for p in $plays; do pk=${p:r}.poke
    if [[ -f $pk ]]; then za=$(sed -nE 's/.*FFFE10=([0-9A-F]{4}).*/\1/p' $pk); (( ${collacts[(Ie)$za]} )) || continue; fi
    keep_+=($p); done; plays=($keep_)
fi
playrun() { kind=$1; p=$2; n=$(wc -l < $p); (( n > 0 )) || return 0; d=$work/$kind/play-${p:t:r}; mkdir -p $d
  env ${=$(kenv $kind)} PS_ROMUSE=$d PS_PTRS=$d/ptrs.txt PS_POLL_REPLAY=$p \
    $tr --headless --frames $((n * 2 + 600)) --trace-out /dev/null $evrom >/dev/null 2>&1; }
print "  the owner's plays: ${#plays}"
for p in $plays; do playrun cpu $p & playrun dma $p & playrun z80 $p & wait; done
# the level-load table (24-byte entries of tagged pointers, indexed by zone/act and special cases
# such as an intro or a restart): every entry's pointers, read or not
python3 -c "
r=open('$rom','rb').read(); t=0x$llb
print('\n'.join('%06X' % a for a in range(t, t + 24 * 64, 4) if 0x200 <= int.from_bytes(r[a+1:a+4],'big') < len(r)))" > $work/llb_ptrs.txt
# a per-game table of pointers read once and then used as a base (ptrtab=ADDR:COUNT longs): SHK's collision
# indexes (\$98100, two per zone/act) - Mushroom Hill 1's pair was left at its cartridge address, Sonic fell
# through the floor two seconds in
python3 -c "
r=open('$rom','rb').read(); a0,n=(int(x,16) for x in '${ptrtab:-0:0}'.split(':'))
print('\n'.join('%06X' % a for a in range(a0, a0 + 4 * n, 4) if n and 0x200 <= int.from_bytes(r[a:a+4],'big') < len(r)))" >> $work/llb_ptrs.txt
# SHK's object pointer table (\$94EA2: 441 routines by object id, lea'd at \$1B6C6; SHK's code in SH3K and
# SHBS too): every entry, read or not - an object only a teleport met (Mushroom Hill 1: id 314, \$01D106) kept
# its cartridge address though its code was in the image, and the object loop jumped into the BIOS
python3 -c "
r=open('$rom','rb').read(); t=0x94EA2
if r[0x1B6C6:0x1B6CA] == t.to_bytes(4, 'big'):
    print('\n'.join('%06X' % a for a in range(t, t + 4 * 441, 4) if 0x200 <= int.from_bytes(r[a:a+4],'big') < len(r)))" >> $work/llb_ptrs.txt
# the pattern load cues (plc=TABLE, SHK's code: \$9238C): every list whole and every art pointer in them, as
# shk_disc.sh - lists 00 and 02 (the HUD's and the rings' art, for every level) kept cartridge pointers no run read
# as a long, and SH3K' disc decompressed whatever the Mega CD has there into Angel Island's tiles
plcforce=()
if [[ -n ${plc:-} ]]; then
  python3 $here/plc.py $rom $plc all $work/plc_ptrs.txt $work/plc_force.txt >/dev/null
  plcend=$(python3 -c "
r = open('$rom', 'rb').read(); t = 0x$plc; w = int.from_bytes(r[t:t + 2], 'big'); e = t
for i in range(w // 2):
    a = t + int.from_bytes(r[t + 2 * i:t + 2 * i + 2], 'big'); n = int.from_bytes(r[a:a + 2], 'big', signed=True); e = max(e, a + 2 + (n + 1) * 6)
print('%X' % e)")
  cat $work/plc_ptrs.txt >> $work/llb_ptrs.txt; plcforce=(--force $plc-$plcend)
fi
cat $work/cpu/*/ptrs.txt $work/llb_ptrs.txt | sort -u > $work/ptrs.all
# two "pointers" 2 bytes apart cannot both be: a word before a pointer (a count, an index) and the pointer's high word
# were read as one long (SHK's art list \$924DC: count 3 and \$0019.. read as \$00030019 and relocated - the count
# became \$22, the load queue overflowed into the decompressor's state, Knuckles' level load crashed). The earlier
# one goes when its high word is small (a count), else the later one
python3 -c "
import os
r = open('$rom', 'rb').read(); a = sorted(int(l, 16) for l in open('$work/ptrs.all') if l.strip()); s = set(a)
L = lambda x: int.from_bytes(r[x:x + 4], 'big')
known = {int(l, 16) for l in open('$work/plc_ptrs.txt')} if os.path.exists('$work/plc_ptrs.txt') else set()
drop = set()
for x in a:                        # a PLC art pointer (plc.py: the lists' own structure) is never the one dropped - the
    if x + 2 in s and x not in drop:   # art's low word and the VRAM word after it, \$2D2ABC80, read as a long had won
        drop.add(x + 2 if x in known else x if x + 2 in known else x if L(x) >> 16 < 0x100 else x + 2)
open('$work/ptrs.txt', 'w').writelines('%06X\n' % x for x in a if x not in drop)
print('  %d overlapping pointer guesses dropped' % len(drop))"
ex=(); for f in $work/cpu/*/*.bin $work/dma/*/*.bin; do ex+=(--exec $f); done
print "2/5 code ties, named tables"
( cd $g && $py $here/relocate.py $rom recomp.json $work/probe $ex --all-code \
    --map 000000-400000=400000 --targets-out $work/targets.txt --funcs-out $work/funcs.txt >/dev/null 2>&1 )
$py $here/code_refs.py $rom $work/refs.txt $work/cpu/*/*.bin --funcs $work/funcs.txt
print "3/5 sound driver banks"
zp=(); blobs=()
if [[ $driver == rom:* ]]; then                   # driver copied as it is: patch the ROM
  python3 $here/z80plan_s3.py $rom ${driver#rom:} $zwin $work/z80fixed.txt $work/z80patch.txt $work/z80/*/*.bin
  for p in $(cat $work/z80patch.txt); do zp+=(--patch $p); done
else                                              # unpacked into Z80 RAM: patch it there after the loader
  parts=(${(s.:.)driver}); loader=${parts[2]}
  PS_Z80_DUMP=$work/z80dump.bin $tr --headless --frames 600 --trace-out /dev/null $evrom >/dev/null 2>&1
  python3 $here/z80plan_ram.py $work/z80dump.bin $zwin $work/z80fixed.txt $work/z80ram.txt \
    --table ${parts[3]}:${parts[4]} --table ${parts[5]}:${parts[6]} $work/z80/*/*.bin
  python3 -c "
import sys
out=bytearray()
for l in open('$work/z80ram.txt'):
    o,v=l.split(); out+=int(o,16).to_bytes(2,'big')+int(v,16).to_bytes(2,'big')
open('$work/z80patch.bin','wb').write(out)"
fi
fixed=(); for r in $(cat $work/z80fixed.txt); do fixed+=(--fixed $r); done
print "4/5 helpers"
# the DMA queue: games/dmaqueue_map.s, as SH2 and 3 (dmaqueue.s sent a word-RAM source as it was - it reaches the
# VDP one word late: Knuckles' Mushroom Hill drew its background tiles shifted, noise), at \$200600 (up to \$200 bytes),
# the images from \$200800. Its art ranges: artfix's ranges fixed in banks 2 (\$0A0000) and 3 (\$0E0000)
a2=(1 1); a3=(1 1); for x in $artfix; do [[ $x == *=0A0000 ]] && a2=(${(s:-:)${x%%=*}}); [[ $x == *=0E0000 ]] && a3=(${(s:-:)${x%%=*}}); done
m68k-elf-as -m68000 --defsym QBASE=0xFB00 --defsym QEND=0xFBFC --defsym ART2LO=0x$a2[1] --defsym ART2HI=0x$a2[2] \
  --defsym ART3LO=0x$a3[1] --defsym ART3HI=0x$a3[2] -o $work/dq.o $here/games/dmaqueue_map.s
m68k-elf-ld -Ttext=0x200600 -o $work/dq.elf $work/dq.o; m68k-elf-objcopy -O binary $work/dq.elf $work/dq.bin
(( $(wc -c < $work/dq.bin) <= 0x200 )) || { print -u2 "dmaqueue_map.s: over 512 bytes (images start at \$200800)"; exit 1; }
# ABSORB: the VBlank pending from the load (interrupts off) taken by an empty handler - as the game it would
# have counted one VBlank more than the cartridge (SHK: $FFFE0C 1 ahead from Mushroom Hill 1's load), as sh3_disc.sh
m68k-elf-as -m68000 --defsym ABSORB=1 --defsym LOADSCREEN=1 -o $work/sw.o $here/swap.s; m68k-elf-ld -Ttext=0xFFFD20 --oformat=binary -o $work/swap.bin $work/sw.o
# image NAME MODES TARGET_GROUP SWITCH_MODES
image() { name=$1; modes=$2; tg=$3; sw=$4
  mm=(); for x in ${(s:+:)modes}; do mm+=($(printf '%02X' $((0x$x)))); done
  cd_=cpu; dd_=dma; um=$modes                     # the zone image by zone/act when zkeys names its acts
  [[ $name != front && -n $zkeys ]] && { cd_=zcpu; dd_=zdma; um=$zkeys; }
  exm=()
  if [[ $cd_ == zcpu ]]; then for k in ${(s:+:)zkeys}; do zk=$(printf '%02X%02X' $((0x${k%.*})) $((0x${k#*.})))
      for f in $work/zcpu/*/$zk.bin(N); do exm+=(--exec $f); done; done
  else for f in $work/cpu/*/*.bin; do (( ${mm[(Ie)${${f:t}[1,2]}]} )) && exm+=(--exec $f); done; fi
  ( cd $g && $py $here/relocate.py $rom recomp.json $work/probe_$name $exm \
      --map 000000-400000=400000 --funcs-out $work/funcs_$name.txt --targets-out $work/targets_$name.txt >/dev/null 2>&1 )
  # a zone image by zone/act: its code's own targets and ties - the whole game's (every zone's code, 4 MB) tied and
  # margined 100 KB its Angel Island 1 never runs (433 KB for 328); its own: 296 KB
  tg_=$work/targets.txt; rf_=$work/refs.txt
  if [[ $cd_ == zcpu ]]; then tg_=$work/targets_$name.txt; rf_=$work/refs_$name.txt
    $py $here/code_refs.py $rom $rf_ ${exm:#--exec} --funcs $work/funcs_$name.txt >/dev/null; fi
  dsel=(--use); dpl=(); [[ -n ${dmabank:-} ]] && { dsel=(--dma-use); dpl=(--dma-place $dmabank); }
  # collision (SHK's code: shk, sh3k, shbs): the angle and height arrays (\$96000, \$96100, rotated \$97100) are
  # read as base + index (each from its own lea: each whole, not together), and each act's block-index pair (pointer at \$98100 + zone x 8 + act x 4: SHK's interleaved,
  # P..P+\$600; a locked-on SH3 act's side by side, P..P+\$C00) - kept whole and at their distances in a level image.
  # Only the pages the evidence read had been placed: Mushroom Hill 1's floor at x \$6F8 read code for its height
  # (\$96B00-\$97000 not placed, \$97000 elsewhere) and the player's y went 2 pixels off (disc_vs_cart: read 1689)
  coll=()
  if [[ $name != front && -n ${collacts:-} ]]; then          # the games that name their acts (SHK: Mushroom Hill 1)
    coll=(--force 96000-98100 --rigid 96000-96100 --rigid 96100-97100 --rigid 97100-98100 --apart 96100 --apart 97100)   # each its own lea: whole, apart (joined, 8.75 KB found no hole)
    for k in ${collacts:-}; do
      cp_=$(python3 -c "
r = open('$rom', 'rb').read(); z, a = int('$k'[:2], 16), int('$k'[2:], 16); t = 0x98100 + z * 8 + a * 4
p = int.from_bytes(r[t:t + 4], 'big') & 0xFFFFFE
print('%06X-%06X' % (p, p + (0x600 if p < 0x260000 else 0xC00)) if 0x200 <= p < len(r) else '')")
      [[ -n $cp_ ]] && coll+=(--force $cp_ --rigid $cp_)
    done
  fi
  zp_() { python3 $here/zonepack.py $romsize --rom $rom \
    --use "$work/$cd_/*:$um" $dsel "$work/$dd_/*:$um" $dpl $artfix $rigid $coll \
    --near $tg_:$nearsz --gap $1 $fixed --refs $rf_ --force $llb-$(printf '%X' $((0x$llb + 24 * 64))) \
    --force-file $work/funcs_$name.txt $plcforce ${xforce:-} --place 200800-23F000,020000-040000 > $work/map_$name.txt; }
  # an image that does not fit is packed again with data split where nothing is read (smaller merge gaps)
  zp_ $gapsz 2>/dev/null || zp_ 0x200 2>/dev/null || zp_ 0x80
  # the DMA queue's moved ranges (dmaqueue_map.s "moved"): the cartridge ranges this image holds elsewhere and its
  # runs DMA from - the games queue base + offset, so a cartridge address. References to the art banks stay
  # cartridge addresses (relocate.py --keep, dmaqueue_map.s NOVIRT): no virtual $0A0000 to confuse with the game's own
  # Data only DMA reads (no CPU read in the runs) keeps its cartridge address in references too ($work/keep_NAME.txt,
  # relocate.py --keep): the game adds a frame's offset to its base, and the image may hold the data in pieces placed
  # apart - SHK's $18B200-$18EB00 art in two, the base relocated into the first and $18E664 read past its end
  python3 - $work/map_$name.txt $work/dq_moved_$name.s $romsize $um "$work/$dd_/*" "$work/$cd_/*" $work/keep_$name.txt <<'PY'
import glob, os, sys
mp, outp, n, modes, dd, cd, kp = sys.argv[1], sys.argv[2], int(sys.argv[3], 0), sys.argv[4], sys.argv[5], sys.argv[6], sys.argv[7]
hi = {int(x, 16) for x in modes.split('+') if '.' not in x}        # modes (key high byte), or Z.A: a whole key
full = {int(x.split('.')[0], 16) << 8 | int(x.split('.')[1], 16) for x in modes.split('+') if '.' in x}
def reads(d):
    acc = bytearray(n // 8 + 1)
    for f in glob.glob(os.path.join(d, '*.bin')):
        k = int(os.path.basename(f)[:-4].split('_')[-1][:4], 16)
        if k >> 8 not in hi and k not in full: continue
        r = open(f, 'rb').read(); h = len(r) // 2
        for i, x in enumerate(r[h:h + min(h, len(acc))]):
            if x: acc[i] |= x
    return acc
acc, cpu = reads(dd), reads(cd)
m = [(int(a.split('-')[0], 16), int(a.split('-')[1].split('=')[0], 16), int(a.split('=')[1], 16)) for a in open(mp).read().strip().split(',')]
# a cartridge address below $020000 is the BIOS ROM on the disc - never a game's source (SHK's $E34A tiles), so it
# is moved too; $020000-$03FFFF is the program RAM window's own; the art banks are the first list's (fixed)
out = [(lo, min(hi_, 0x20000) if lo < 0x20000 else hi_, new) for lo, hi_, new in m
       if (0x200 <= lo < 0x20000 or lo >= 0x40000) and new not in (0x0A0000, 0x0E0000)
       and any(acc[lo // 8:(hi_ + 7) // 8])]
open(outp, 'w').write(''.join(f'\t.long\t0x{lo:06X}, 0x{hi_:06X}, 0x{new:06X}\n' for lo, hi_, new in out))
keep = [(lo, hi_) for lo, hi_, new in out if lo >= 0x40000 and not any(cpu[lo // 8:(hi_ + 7) // 8])]
open(kp, 'w').write(''.join(f'--keep\n{lo:06X}-{hi_:06X}\n' for lo, hi_ in keep))
print(f'  {len(out)} DMA source ranges moved, {len(keep)} only DMA reads (references kept)', file=sys.stderr)
PY
  ( cd $work && cp dq_moved_$name.s dq_moved.s && m68k-elf-as -m68000 -I $work --defsym MOVED=1 --defsym NOVIRT=1 --defsym QBASE=0xFB00 \
    --defsym QEND=0xFBFC --defsym ART2LO=0x$a2[1] --defsym ART2HI=0x$a2[2] --defsym ART3LO=0x$a3[1] --defsym ART3HI=0x$a3[2] \
    -o dq_$name.o $here/games/dmaqueue_map.s && m68k-elf-ld -Ttext=0x200600 -o dq_$name.elf dq_$name.o \
    && m68k-elf-objcopy -O binary dq_$name.elf dq_$name.bin )
  (( $(wc -c < $work/dq_$name.bin) <= 0x200 )) || { print -u2 "$name: the DMA queue with its moved ranges is over 512 bytes"; exit 1; }
  python3 - $rom $work/map_$name.txt $work/desc_$name.bin $mainloop $vbl $hbl <<'PY'
import sys
rom = open(sys.argv[1], 'rb').read()
m = [(int(a.split('-')[0], 16), int(a.split('-')[1].split('=')[0], 16), int(a.split('=')[1], 16))
     for a in open(sys.argv[2]).read().strip().split(',')]
f = lambda x: x if x >= 0xFF0000 else next(new + x - lo for lo, hi, new in m if lo <= x < hi)
v = lambda i: int.from_bytes(rom[i * 4:i * 4 + 4], 'big')
vb = v(30) if sys.argv[5] == 'vec' else int(sys.argv[5], 16)
hb = v(28) if sys.argv[6] == 'vec' else int(sys.argv[6], 16)
d = f(vb).to_bytes(4, 'big') + f(hb).to_bytes(4, 'big') + f(int(sys.argv[4], 16)).to_bytes(4, 'big') + (0xFFFFFE00).to_bytes(4, 'big')
open(sys.argv[3], 'wb').write(d)
PY
  m68k-elf-as -m68000 -I $work --defsym GROUP=$tg -o $work/th.o $here/thunk.s
  m68k-elf-ld -Ttext=0x200510 --oformat=binary -o $work/thunk_$name.bin $work/th.o
  # the thunk ends before the DMA helper at $200600 (ABSORB's 30 bytes once made it 246: its last 6 overwrote the helper's
  # first instruction and SHK hung in its first VBlank)
  (( $(wc -c < $work/thunk_$name.bin) <= 0xF0 )) || { print -u2 "$name: the switch thunk is over \$F0 bytes (the DMA helper is at \$200600)"; exit 1; }
  tp=(); for md in ${(s:,:)sw}; do tp+=(--patch $(printf '%X' $((0x$modetab + 0x$md)))=00200510); done
  zb=()
  if [[ $driver == ram:* ]]; then                 # Z80 RAM patcher at $23F000, after the loader
    ld=$(python3 -c "
m=[(int(a.split('-')[0],16),int(a.split('-')[1].split('=')[0],16),int(a.split('=')[1],16)) for a in open('$work/map_$name.txt').read().strip().split(',')]
v=0x$loader; print('%X'%next(new+v-lo for lo,hi,new in m if lo<=v<hi))")
    # the loader's first instruction (move.w #$100,$A11100, 8 bytes) becomes jmp helper + nop;
    # the helper takes the Z80 bus itself and calls the loader's rest
    ( cd $work && m68k-elf-as -m68000 -I $work --defsym SNDLOAD=0x$(printf '%X' $(( 0x$ld + 8 ))) -o z.o $here/games/z80ram.s \
      && m68k-elf-ld -Ttext=0x23F000 --oformat=binary -o z80ram_$name.bin z.o )
    zb=(--patch $loader=4EF90023F0004E71 --blob 23F000=$work/z80ram_$name.bin)
  fi
  keep=(); for x in $artfix; do [[ $x == *-*=* ]] && keep+=(--keep ${x%%=*}); done   # the art banks: see the DMA queue
  [[ -s $work/keep_$name.txt ]] && keep+=(${(f)"$(< $work/keep_$name.txt)"})
  pt=(); for p in $patches; do pt+=(--patch $p); done
  # A+B+C+Start back to the menu (games/home.s at $200200): the pad read (ReadJoypads, found by its first two
  # instructions) jumps there
  joy=$(python3 -c "import sys; print('%X' % open(sys.argv[1], 'rb').read().find(bytes.fromhex('41F8F60443F900A10003')))" $rom)
  [[ -f $work/home.bin ]] || { m68k-elf-as -m68000 -o $work/home.o $here/games/home.s && m68k-elf-ld -Ttext=0x200200 --oformat=binary -o $work/home.bin $work/home.o; }
  [[ $joy != -1 && $joy != "-1" ]] && pt+=(--patch $joy=4EF900200200 --blob 200200=$work/home.bin)
  if [[ -n ${lockhdr:-} ]]; then                  # SHK reads the locked-on cartridge's header
    python3 -c "r=open('$lockhdr','rb').read(); open('$work/lockhdr.bin','wb').write(r[0x100:0x200])"   # ($200100 name,
    pt+=(--blob 200100=$work/lockhdr.bin)         # $200180 serial: SH1 = SHBS's full game)
  fi
  # the object table (objtab=ADDR:COUNT:DELETE): every entry relocated, and an object whose code this image does not
  # hold (no run met it) pointed at DeleteObject - it removes itself as it spawns (SH3's object \$2D in Angel
  # Island 1 had kept its cartridge address and the disc jumped into its sprite renderer)
  ot=(); if [[ -n ${objtab:-} ]]; then
    ota=${objtab%%:*}; otn=${${objtab#*:}%%:*}; otd=${objtab##*:}
    ot=(--data $ota-$(printf %X $((0x$ota + 4 * otn))))
    for e in $(python3 -c "
r = open('$rom', 'rb').read()
m = [(int(a.split('-')[0], 16), int(a.split('-')[1].split('=')[0], 16), int(a.split('=')[1], 16)) for a in open('$work/map_$name.txt').read().strip().split(',')]
d = next(new + 0x$otd - lo for lo, hi, new in m if lo <= 0x$otd < hi)
for t in range(0x$ota, 0x$ota + 4 * $otn, 4):
    v = int.from_bytes(r[t:t + 4], 'big')
    if 0x200 <= v < len(r) and not any(lo <= v < hi for lo, hi, _ in m): print('%X=%08X' % (t, d))"); do ot+=(--patch $e); done
    print -u2 "  $name: $(( (${#ot} - 2) / 2 )) object entries without their code -> DeleteObject"
  fi
  ( cd $g && $py $here/relocate.py $rom recomp.json $out.$name --strict-imm --scan-tables --ptrs $work/ptrs.txt $ex --all-code --map $(cat $work/map_$name.txt) $keep \
      $pt --patch $dmaq=4EF900200600 $zp $tp $zb $ot \
      --blob 200600=$work/dq_$name.bin --blob 200500=$work/desc_$name.bin --blob 200510=$work/thunk_$name.bin | head -1 ) }
print "5/5 images"
if [[ -n $zone ]]; then
  image front $front $zgroup $frontsw
  image zone1 $zone $card $zonesw
  print "build_disc.py --game $card:$out.front --image $zgroup:$out.zone1"
else                                              # one image: nothing to switch to
  image front $front 0 ""
  print "build_disc.py --game $card:$out.front"
fi
