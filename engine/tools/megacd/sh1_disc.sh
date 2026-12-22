#!/bin/zsh
# sh1_disc.sh WORK OUTPREFIX: SH1 for the Mega CD compilation disc as one image per zone (0.7.1).
# WORK is ultimate_sh.sh's work folder: ev/*/ZZAA.bin (the tracer's PS_ROMUSE captures, keyed by zone
# and act), ptrs.txt, s1_bs.bin (the BuildSprites helper). Writes OUTPREFIX.front (card 1: title, Green
# Hill, the special stage, the ending - what fits today) and OUTPREFIX.zone1..5 (Labyrinth, Marble, Star
# Light, Spring Yard, Scrap Brain + Final Zone), and prints build_disc.py's arguments (groups 13-17).
# Every image keeps ROM $000000-$03DCF2 (the code and shared data) at $200000 + address, so code
# pointers stay valid across a switch; the zone's own data from ROM $03DCF2 up is packed into the
# program-RAM window $020000-$03FFFF (zones need 78-98 KB of its 128). games/sh1_zone.s switches:
# the main loop's dispatch sends the modes a zone image lacks to the front, the Level entry sends
# another zone to its image.
set -eu
here=${0:A:h}; root=$here/../../..
work=${1:?usage: sh1_disc.sh WORK OUTPREFIX}; out=${2:?usage: sh1_disc.sh WORK OUTPREFIX}
rom=${ROM:-$root/../roms/sh1.bin}; py=$root/engine/.venv/bin/python; g=$root/games/sh1
t=$work/s1z; mkdir -p $t
# boot evidence (frames 0-60, which the captures skip for the checksum loop that reads the whole ROM): only
# its executed half, so the boot code's operands count as run (--strict-imm: VDPSetupGame's move.w $12A0)
if [[ ! -d $work/ev/boot ]]; then
  ninja -C $g/build-trace >/dev/null
  mkdir -p $work/ev/boot
  PS_ROMUSE=$work/ev/boot PS_ROMUSE_FROM=0 $g/build-trace/genrecomp_build/genrecomp_trace --headless --frames 60 \
    --trace-out /dev/null $rom >/dev/null 2>&1
  for f in $work/ev/boot/*.bin(N); do $py -c "
import sys; d = bytearray(open(sys.argv[1], 'rb').read()); d[2 + 65536:] = bytes(len(d) - 2 - 65536)
open(sys.argv[1], 'wb').write(d)" $f; done
fi
m68k-elf-as -m68000 --defsym DESC=0x23FF00 --defsym LOADSCREEN=1 -o $t/sw.o $here/swap.s
m68k-elf-ld -Ttext=0xFFFD20 --oformat=binary -o $t/swap.bin $t/sw.o
python3 -c "import sys; sys.stdout.buffer.write(bytes.fromhex('00200B10' '00201126' '00200388' '00FFFE00'))" > $t/desc.bin
# (games/sh1_sega.s took 2 VBlanks off v_vbla_count at the title: the menu left the VDP's VBlank interrupt on,
# which the IP now turns off before every game - ip.s start - so the one-game disc and the compilation count alike)
# the SEGA voice (games/sh1_voice.s): the whole PCM in program-RAM bank 2 (virtual $0A0000: window $039688),
# PlaySega ($71FAC) played from there - the front's bank 1 has Green Hill's data where its last 16 KB would be
m68k-elf-as -m68000 -o $t/home.o $here/games/home.s && m68k-elf-ld -Ttext=0x23E400 --oformat=binary -o $t/home.bin $t/home.o   # A+B+C+Start: the menu
m68k-elf-as -m68000 -o $t/voice.o $here/games/sh1_voice.s && m68k-elf-ld -Ttext=0x23E300 --oformat=binary -o $t/voice.bin $t/voice.o
(( $(wc -c < $t/voice.bin) <= 0xD00 )) || { print -u2 "sh1_voice.s: past \$23F000"; exit 1; }
python3 -c "import sys; sys.stdout.buffer.write(open(sys.argv[1], 'rb').read()[0x079688:0x080000])" $rom > $t/voicepcm.bin
common=(--strict-imm --data 071990-0719CC --data 071A9C-071AE8 --data 078B44-078C08
        --patch 33A=4E714E71 --patch 356=0080 --patch 36E=3F3F --patch D922=003F
        --patch D700=4EB90023E000 --blob 23E000=$work/s1_bs.bin
        --patch 11E6=4EF90023E400 --blob 23E400=$t/home.bin
        --patch 388=4EB90023F0004E714E714E71 --patch 37A2=4EF90023F004 --blob 23FF00=$t/desc.bin)
helper() {  # NAME ZONE ZONE2 MODES [--defsym ACTMIN=.. / ACTMAX=..]
  m68k-elf-as -m68000 -I $t --defsym ZONE=$2 --defsym ZONE2=$3 --defsym MODES=$4 --defsym VBLFIX=${VBLFIX:-1} ${@:5} -o $t/h$1.o $here/games/sh1_zone.s
  m68k-elf-ld -Ttext=0x23F000 --oformat=binary -o $t/h$1.bin $t/h$1.o; }
# the sound tables' pointers, played or not (MusicIndex $071A9C: 19 songs, the effects $078B44: 49, the PSG
# envelopes $071990: 15): an effect no capture heard would keep its cartridge address and send the driver
# into a loop on the disc
python3 -c "
for t, n in ((0x071A9C, 19), (0x078B44, 49), (0x071990, 15)):
    print('\n'.join('%06X' % (t + 4 * i) for i in range(n)))" | cat - $work/ptrs.txt | sort -u |
  python3 -c "
import sys; rom = open('$rom', 'rb').read()   # LevelSizeArray (\$5F1C, 28 entries of 12 bytes): limits read as longs (left:right = \$00001800)
for l in sys.stdin:   # look like ROM addresses to the tracer - never pointers
    a = int(l, 16); v = int.from_bytes(rom[a:a + 4], 'big')
    if 0x5F1C <= a < 0x5F1C + 12 * 28: continue
    if a >= 0x20000 and v < 0x10000: continue   # art and collision maps (\$2222, \$EEEE ...): data, not low-ROM pointers
    if 0x1CADA <= a < 0x1CF1A: continue         # the HUD's digits (uncompressed, among the code): 0066 1000 runs
    if v >> 16 and not v & 0xF111F111: continue  # two colour words (\$1C54 palettes: 0006 0066 -> a colour changed)
    if 0x21AFE <= a < 0x70000: continue         # Sonic's art (\$21AFE-\$2BC1E) up to the sound driver: art, Nemesis streams,
                                                #  layouts - no long pointers. Pixel runs like 0003 3332 were "relocated"
                                                #  (318 bytes of Sonic's art, Green Hill's Nemesis art): stray pixels on the disc
    sys.stdout.write(l)" > $t/ptrs.txt
# the pattern load cues (ArtLoadCues $01D612, plc.py): every list's art pointers, read or not - a list no capture
# loaded (the ending's, a boss's after a death) kept its cartridge addresses (22 of 189)
python3 $here/plc.py $rom 1D612 all $t/plc_ptrs.txt $t/plc_force.txt >/dev/null
sort -u $t/ptrs.txt $t/plc_ptrs.txt -o $t/ptrs.txt
# code ties and the addresses code names (tables come whole with them, offset tables to their last entry):
# a probe relocation over every capture, then code_refs.py
exall=(); for f in $work/ev/*/*.bin(N); do exall+=(--exec $f); done
( cd $g && $py $here/relocate.py $rom recomp.json $t/probe --ptrs $t/ptrs.txt $exall --all-code \
    --map 000000-080000=200000 --targets-out $t/targets.txt --funcs-out $t/funcs.txt >/dev/null 2>&1 )
$py $here/code_refs.py $rom $t/refs.txt $work/ev/*/*.bin(N) --funcs $t/funcs.txt >/dev/null
# palette data (what PalPointers $2168 names, 20 entries of pointer, RAM, length): its word pairs ($0000 $0ACE)
# read like low-ROM pointers to the tracer - not pointers (demo and other low-ROM data pointers are)
$py - $t/ptrs.txt $rom <<'P'
import sys
ptrs, rom = sys.argv[1], open(sys.argv[2], 'rb').read()
W = lambda a: int.from_bytes(rom[a:a + 2], 'big'); L = lambda a: int.from_bytes(rom[a:a + 4], 'big')
pal = [(L(0x2168 + 8 * i), L(0x2168 + 8 * i) + 4 * (W(0x2168 + 8 * i + 6) + 1)) for i in range(20)]   # length: longs - 1
lo, hi = min(a for a, _ in pal), max(b for _, b in pal)
keep = [l for l in open(ptrs) if not lo <= int(l, 16) < hi]
open(ptrs, 'w').writelines(keep)

P
# data two zones read (common tables, read sparsely): forced into every zone image
$py - $work/ev > $t/shared.txt <<'P'
import glob, sys, numpy as np
zones = {}
for f in glob.glob(sys.argv[1] + '/*/[0-9A-F][0-9A-F]??.bin'):
    d = np.frombuffer(open(f, 'rb').read()[2:], dtype=np.uint8); k = int(f.split('/')[-1][:2], 16)
    if d.size == 131072 and k < 6: zones[k] = zones.get(k, 0) | np.unpackbits(d[:65536] | d[65536:])
b = sum(np.asarray(v).reshape(-1, 0x100).any(1).astype(int) for v in zones.values()) >= 2
b[:0x3DCF2 // 0x100 + 1] = False
b[0x079700 // 0x100:] = False      # past the sound effects (the SEGA voice): a zone that reads it has it in its own captures
idx = np.flatnonzero(b); s = p = idx[0]; runs = []
for i in idx[1:]:
    if i - p > 1: runs.append((s, p)); s = i
    p = i
runs.append((s, p)); print(' '.join('--force %06X-%06X' % (s * 0x100, (e + 1) * 0x100) for s, e in runs))
P
# songs and sound effects (MusicIndex $071A9C, SFX index $078B44): SMPS data addresses its parts by offsets
# from its start, so each comes whole and in one piece: every effect, and the songs the zone can play (the
# drowning countdown in the water zone) - an unheard one would otherwise send the 68000 driver into garbage
for z in 1 2 3 4 5 6; do $py - $work/ev $z $rom > $t/songs$z.txt <<'P'
import glob, sys, numpy as np
ev, z, rom = sys.argv[1], int(sys.argv[2]), open(sys.argv[3], 'rb').read()
keys = ['0502'] if z == 6 else ['0500', '0501'] if z == 5 else ['%02X??' % z]   # image 6: Final Zone
u = 0
for f in [f for k in keys for f in glob.glob(ev + '/*/%s.bin' % k)]:
    d = np.frombuffer(open(f, 'rb').read()[2:], dtype=np.uint8)
    if d.size == 131072: u = u | np.unpackbits(d[:65536] | d[65536:])
u = np.asarray(u)
def table(t, n): return [int.from_bytes(rom[t + 4 * i:t + 4 * i + 4], 'big') for i in range(n)]
songs, sfx = table(0x071A9C, 19), table(0x078B44, 49)
starts = sorted(set(songs + sfx)); ends = dict(zip(starts, starts[1:] + [0x079700]))
# every effect; the songs this zone's captures played, those any level can play (invincibility $87, extra
# life $88, act clear $8E), and the drowning countdown ($92) in the water zone (1: Labyrinth, SBZ act 3)
keep = set(sfx) | {songs[m - 0x81] for m in (0x87, 0x88, 0x8E)} | ({songs[0x92 - 0x81]} if z == 1 else set())
keep |= {lo for lo in songs if u[lo:ends[lo]].any()}
if z <= 4: keep |= set(songs)   # room for every song (a boss or an act's own music the captures missed)
args = []
for lo in sorted(keep):
    args += ['--force', '%06X-%06X' % (lo, ends[lo]), '--rigid', '%06X-%06X' % (lo, ends[lo])]
print(' '.join(args))
P
done
# the object lists whole (ObjPos_Index $06B000: per zone, 4 acts x 2 word offsets): the zone's acts' lists ($FFFF-
# ended, 6-byte entries) and ObjPos_Null ($071360, every act's second list) - the loader walks them both ways from where
# the camera is, so a list read only in part by the captures (a teleport, a death sends the camera back) left holes other
# data filled, and ObjPos_Null was in no image at all: objects from whatever lay there (SH1 teleport runs: 16 of
# 40 hung or parted)
for z in 1 2 3 4 5 6; do $py - $z $rom > $t/objpos$z.txt <<'P'
import sys
z, r = int(sys.argv[1]), open(sys.argv[2], 'rb').read(); t = 0x6B000
acts = {5: [(5, 0), (5, 1)], 6: [(5, 2)], 1: [(1, a) for a in range(4)]}.get(z, [(z, a) for a in range(4)])
def end(s):
    while int.from_bytes(r[s:s + 2], 'big') != 0xFFFF: s += 6
    return s + 6
out = set()
for zz, a in acts:
    for k in (0, 1):
        s = t + int.from_bytes(r[t + 2 * (zz * 8 + 2 * a + k):][:2], 'big'); out.add((s, end(s)))
print(' '.join(f'--force {lo:06X}-{hi:06X}' for lo, hi in sorted(out)))
P
done
# the Nemesis art a zone's captures read from, whole (plc.py's extents): a stream read in part - a load a death or
# a teleport cut short (Marble Zone 3's boss art $05D4C6) - was placed in part, the rest of its bytes other data; on
# the disc the decompressor built its code table from them and wrote past $FFAA00 over the RAM vectors (a hang)
for z in 1 2 3 4 5 6; do $py - $work/ev $z $t/plc_force.txt $t/shared.txt > $t/plcart$z.txt <<'P'
import glob, sys
ev, z, arts = sys.argv[1], int(sys.argv[2]), [tuple(int(x, 16) for x in l.split('-')) for l in open(sys.argv[3]).read().split()]
keys = ['0502'] if z == 6 else ['0500', '0501'] if z == 5 else ['%02X??' % z]
rd = bytearray(0x10000)
for f in [f for k in keys for f in glob.glob(ev + '/*/%s.bin' % k)]:
    d = open(f, 'rb').read()[2:]
    if len(d) == 131072:
        for i in range(65536): rd[i] |= d[i] | d[65536 + i]      # either half (as the songs' evidence above)
hit = lambda lo, hi: any(rd[b] for b in range(lo >> 3, (hi + 7) >> 3))
# and every art the shared blocks (shared.txt: 256-byte blocks two zones read, in every image) take in part: Marble
# Zone's boss list holds two arts back to back, the blocks took the first whole and the second's first 58 bytes
sh = [tuple(int(v, 16) for v in x.split('-')) for x in open(sys.argv[4]).read().split() if not x.startswith('--')]
part = lambda lo, hi: any(a < hi and lo < b for a, b in sh)
print(' '.join(f'--force {lo:06X}-{hi:06X}' for lo, hi in sorted(set(arts)) if lo >= 0x3DCF2 and (hit(lo, hi) or part(lo, hi))))
P
done
# a zone's data from ROM $03DCF2 up, packed by zonepack.py into the program-RAM window. The collision data
# ($061F00-$0654FF: angle map, height arrays, the zones' indexes) comes whole, as one piece - read as base +
# index, its rarely read entries are where a lost ring bounces; the SEGA voice
# ($079700-$07FFFF, played by the title only) stays out (left where it was: unmapped in a zone image). ObjPos_Index
# ($06B000: word offsets up to $6360 from the table, past zonepack's offset-table limit) and the zone's object
# lists keep their distances (one rigid piece, other data in its holes): the loader adds the offsets to the
# table's new address
zmap() {  # ZONE ACTS IMAGE (ACTS: the evidence of those acts only, e.g. "0 1"; "" all)
  local use="$work/ev/*:$(printf %02X $1)"
  if [[ -n ${2:-} ]]; then                         # an act subset: its captures linked apart
    local d=$t/ev_z$1_${2// /}; rm -rf $d
    for a in ${=2}; do for f in $work/ev/*/$(printf %02X%02X $1 $a).bin(N); do mkdir -p $d/${f:h:t}; ln -sf $f $d/${f:h:t}/; done; done
    use="$d/*:$(printf %02X $1)"
  fi
  $py $here/zonepack.py 0x80000 --rom $rom --use "$use" ${=$(cat $t/shared.txt)} \
    --fixed 000000-03DCF2=200000 --fixed 079700-080000=079700 --refs $t/refs.txt --near $t/targets.txt:0x200 --scan-tables \
    --rigid 06B000-071400 --force 061F00-065500 --rigid 061F00-065500 ${=$(cat $t/songs$3.txt)} ${=$(cat $t/objpos$3.txt)} ${=$(cat $t/plcart$3.txt)} \
    --place 020000-040000 2> $t/zpack$1.txt | tail -1; tail -1 $t/zpack$1.txt >&2; }
helper front 0 6 0xFF                              # the card: every mode; Green Hill and the ending
ex=(); for f in $work/ev/*/*.bin(N); do ex+=(--exec $f); done
# Green Hill 3's boss (cue $11: Eggman's arts $05CC62-$05E033 and $05F548) and the ending's first art ($05F668) where
# the object lists of zones the front never loads were (Labyrinth $06C218-$06D592, Star Light $06E31E-$06F2A8, Scrap
# Brain $0702A4-$0710D2: only their images read them; the ObjPos piece keeps its distances) - the front had no place
# for them, their pointers kept cartridge addresses and the owner's Green Hill 3 hung at the boss (read 4730). Still
# out: the ending's $05F866 (it runs on into $060000, which the front places at $020000)
( cd $g && $py $here/relocate.py $rom recomp.json $out.front --ptrs $t/ptrs.txt $ex --all-code \
    --map 000000-03DCF2=200000,060000-06C218=020000,05CC62-05D7B0=02C218,06D592-06E31E=02D592,05D7B0-05E034=02E31E,06F2A8-0702A4=02F2A8,05F548-05F866=0302A4,0710D2-07C000=0310D2,03DCF2-041800=03C000 $common --blob 23F000=$t/hfront.bin \
    --patch 71FAC=4EF90023E300 --blob 23E300=$t/voice.bin --blob 0B9688=$t/voicepcm.bin > $t/relocfront.txt; head -1 $t/relocfront.txt )
for z in 1 2 3 4 5 6; do                          # 6: Final Zone (zone 5 act 2), apart: Scrap Brain fills the window
  if (( z == 5 )); then helper z5 5 5 0x0C --defsym ACTMAX=1; acts="0 1"; zz=5
  elif (( z == 6 )); then helper z6 5 5 0x0C --defsym ACTMIN=2; acts="2"; zz=5
  else helper z$z $z $z 0x0C; acts=""; zz=$z; fi
  ex=(); for f in $work/ev/*/0$zz??.bin(N); do ex+=(--exec $f); done
  map=$(zmap $zz "$acts" $z)
  ( cd $g && $py $here/relocate.py $rom recomp.json $out.zone$z --ptrs $t/ptrs.txt $ex --all-code \
      --map $map $common --blob 23F000=$t/hz$z.bin > $t/reloc$z.txt; head -1 $t/reloc$z.txt )
done
print "build_disc.py --game 1:$out.front --image 13:$out.zone1 --image 14:$out.zone2 --image 15:$out.zone3 --image 16:$out.zone4 --image 17:$out.zone5 --image 18:$out.zone6"
