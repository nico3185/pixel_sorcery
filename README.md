# PixelSorcery

![PixelSorcery](img/sorpix.png)

**A hobbyist project.** PixelSorcery is made for fun and for preservation research in spare
time, with no company and no commercial aim behind it. It is not
affiliated with or endorsed by Sega, Disney or any other rights holder. Its own code is free
for any **non-commercial** use (see [Licence](#licence)).

PixelSorcery turns Sega Mega Drive / Genesis games into **native programs**: it takes a
cartridge apart, rebuilds its 68000 and Z80 code as C (static recompilation) and runs it on its
own video, sound and input code, with no emulator in the loop. Every port is checked against
the original game running in Genesis Plus GX until the two agree at every controller poll.

**No ROMs and nothing derived from them are included** (no generated C, disassembly,
graphics, sound, recordings or disc images). Bring your own dumps; every tool reads them on
your machine at build time.

**Status: playable.** Twelve cartridge builds play start to finish as native ports on
**Windows, macOS and Linux**: every title in the table below except `shcd`. The release app
builds each one on all three systems from your own dump, with a launcher and player features
the original never had (widescreen up to 32:9, save states, cheats, controller mapping, session
replay). This is not a demo that boots a title screen: **210 recorded runs, full games
included, are identical to the original at every controller poll, every night.** Also:
- `shk1`, our own Knuckles in Sonic 1 (beta);
- Ultimate SH, every SH title in one program behind a Mega CD-style game-select screen;
- a Mega CD compilation disc built from your cartridges (**alpha**: checked in the reference player, not yet
  on a real console; a path no test run took can still go wrong);
- native `shcd`, in progress.

## Games covered

In the code, folders and scripts each game goes by a codename. This table is the only place
that maps them:

| Codename | Game | ROM file in `../roms/` |
|---|---|---|
| `sh1` | Sonic the Hedgehog (REV00) | `sh1.bin` |
| `sh2` | Sonic the Hedgehog 2 | `sh2.bin` |
| `sh3` | Sonic the Hedgehog 3 | `sh3.bin` |
| `shk` | Sonic & Knuckles | `shk.bin` |
| `sh3k` | Sonic 3 & Knuckles (lock-on) | `sh3k.bin` |
| `shk2` | Knuckles in Sonic 2 (Sonic & Knuckles + Sonic 2 lock-on) | `shk_sh2.bin` |
| `shk1` | Knuckles in Sonic 1 - our own: Knuckles' moves in Sonic 1, built from your Sonic 1 and Knuckles in Sonic 2 dumps | made by `./play.sh shk1` |
| `shbs` | Blue Sphere (Sonic & Knuckles + Sonic 1 lock-on, launcher only) | `shk_sh1.bin` |
| `coi` | Castle of Illusion Starring Mickey Mouse | `coi.md` |
| `qs` | QuackShot Starring Donald Duck (REV00) | `qs.md` |
| `qs-r1` | QuackShot Starring Donald Duck (REV01) | `qs_r1.bin` |
| `woi` | World of Illusion Starring Mickey Mouse and Donald Duck (Europe) | `woi.md` |
| `woi-us` | World of Illusion Starring Mickey Mouse and Donald Duck (USA) | `woi_us.bin` |
| `shp` | Sonic the Hedgehog Pocket Adventure (Neo Geo Pocket Color; early) | `shp.ngc` |
| `shc-sms` | Sonic Chaos (Master System; early) | `shc-sms-sms.sms` |
| `shcd` | Sonic CD (Mega CD; reference player and our compilation disc only) | your own disc |

## Instruction coverage

How sure we are without playing: every recording (self-checks, the owner's play sessions and
full-game TAS input runs) is replayed on the native port and on the original, once with all
of the game's code compiled and again with 30% of it sent through the interpreter. All of them
match the original **exactly at every controller poll**. The table measures how much of each
game that exercises (`engine/tools/kpi.py`, numbers from `docs/kpi/history.csv`,
2026-12-05 17:59):

| Code | Instructions recompiled | Run in verified replays | Left to the interpreter | Recordings that MATCH (compiled / mixed) | Controller polls verified |
|---|---:|---:|---:|---|---:|
| SH1 | 24,180 | 20,399 (84%) | 0 | 79/79 / 79/79 | 903,121 |
| SH2 | 48,735 | 41,228 (85%) | 6 | 74/74 / 74/74 | 2,395,821 |
| SH3 | 68,830 | 46,481 (68%) | 71 | 75/75 / 75/75 | 540,346 |
| SHK | 119,352 | 55,974 (47%) | 64 | 57/59 / 57/59 | 601,708 |
| SH3K | 188,193 | 88,959 (47%) | 137 | 44/44 / 44/44 | 4,142,106 |
| SHK2 | 45,850 | 33,372 (73%) | 0 | 70/70 / 70/70 | 445,246 |
| SHK1 | 37,241 | 20,834 (56%) | 27 | 60/60 / 60/60 | 488,440 |
| COI | 23,587 | 12,632 (54%) | 0 | 59/59 / 59/59 | 1,478,596 |
| QS | 23,163 | 13,085 (56%) | 1 | 28/28 / 28/28 | 248,233 |
| QS-R1 | 23,377 | 10,737 (46%) | 0 | 3/3 / 3/3 | 121,457 |
| WOI | 27,391 | 13,062 (48%) | 33 | 5/5 / 5/5 | 21,491 |
| WOI-US | 27,540 | 7,623 (28%) | 0 | 12/12 / 12/12 | 319,688 |
| **All** | **657,439** | **364,386 (55%)** | **339** | **566/568 / 566/568** | **11,706,253** |

- **Instructions recompiled:** 68000 instructions the recompiler turned into C.
- **Run in verified replays:** of those, the ones the original actually executed during a
  recording whose replay matched. That is code proven equal in behaviour, not just compiled.
- **Left to the interpreter:** instructions the original executed that the recompiler never
  had found when the table was made. These, and code nobody has reached yet, still run, through a
  68000 interpreter with an exact hand-over, so missing coverage costs speed, not correctness.
- Raising "run in verified replays" is the current work: static discovery, every act started
  from the games' level selects, and a novelty-seeking explorer, all automatic.

Below the games, each instruction is checked on its own (`engine/tools/isa/isa_check.py`):
the SingleStepTests 680x0 suite, 500 tests per instruction form, run through the C the
recompiler generates and through the interpreter, comparing registers, flags, memory, next PC
and cycle count. Both pass all 62,000 counted tests with no cycle difference. Tests that end
in an address error (an odd-address word access, which crashes a real console too) are left
out of the count; 491 cases where the suite's CPU differs from Genesis Plus GX are reported as
disputes, and there we follow Genesis Plus GX, the reference every replay is compared against.

## Native, no emulation

A port's executable (e.g. `games/sh2/build/sh2`) contains no emulator:

| Part of the console | In a native port |
|---|---|
| 68000 (game code) | Recompiled C, interpreter for code never found |
| Z80 (sound driver) | Recompiled C (`z80recomp`) |
| VDP (video) | Our renderer: `ps_vdp.c`, `ps_render.c`, Metal/SDL output |
| YM2612 + PSG (sound) | Our synthesis: `ps_synth.c` |
| I/O, pads, save RAM, lock-on | `ps_hw.c` |

Genesis Plus GX is linked only into the *oracle* builds (`<code>_oracle`, `genrecomp_trace`,
`genrecomp_ref`): it runs the original game so each port can be compared with it. It is never
part of what a player runs.

**Enhancements** on top of the original: widescreen up to 32:9 with the extra columns really
drawn, instant save states, a settings menu with controller mapping, cheats, modern water,
recorded sessions, collection launchers.

## Download and play

Get the app from the [releases](https://github.com/nico3185/pixel_sorcery/releases): **Mac** `PixelSorcery-<version>.dmg`
(Apple silicon, macOS 14+; not signed: the first time, System Settings > Privacy & Security > "Open Anyway"),
**Windows** the installer `.exe`, **Linux** `pixelsorcery_<version>_all.deb`. Each file has its `.sha256` beside it.

1. **Install and open it.** The first run sets up its tools (the Mac app offers Apple's Command Line Tools).
2. **Build games.** Point it at the folder holding your own dumps (for SHCD: the disc's `.cue` and your Mega CD
   BIOS); it recognises them by checksum, then compiles the games you tick for your machine.
3. **Your games.** A card per built game with **Play**; **Collections** opens a shelf (all the SH games, the DC
   games) where you go from game to game in fullscreen (the menu's BACK TO GAMES); **Controller...** maps your pad.

In a game: the settings menu (F1, Tab, the pad's Back, or C while paused) has save states with pictures, level
select (the game's own, reached for you), DISPLAY, SOUND & CONTROLS and CHEATS pages. **Rewind mode**: REWIND or
FORWARD (Backspace / `]`, or the pad's triggers) pauses on the last 30 seconds; hold them to move, A plays from there.

**Share a session or crash report** (optional, never automatic): "Share last session or crash report..." shows
the consent text before sending. A crash report adds only the signal name or exception code to your button presses,
version, settings and scrubbed log. The accepted report is replayed against the original and joins regression runs;
use **Withdraw** to remove it. No screenshots, audio or game data are sent.

## Quick start (macOS)

```sh
git clone --recursive https://github.com/nico3185/pixel_sorcery.git PixelSorcery
cd PixelSorcery
brew install cmake ninja sdl2 python m68k-elf-binutils
make setup                          # Python tools, and a check of the system tools
make all ROM_DIR=/path/to/your/dumps   # dumps under any names: found by content, every port and
                                    # every derived image they allow is built (see `make help`)
./play.sh               # list the games
./play.sh sh2           # first run: recompile + build + self-check, then play
./play.sh coi --list    # recorded sessions
```

- **Controls:** arrows; Z/X/C = A/B/C; Return = Start; Esc quits. Gamepads work, and
  CONTROLLER SETUP in the settings menu (F1 or Tab) maps any pad.
- **Apps and launchers:** `engine/tools/make_app.sh sh2`, `./launch.sh` (the SH and DC
  shelves, one version of each game), `./launch.sh sh` or `./launch.sh dc` alone.
- **Check a port yourself:** `engine/tools/recomp.sh ../roms/sh2.bin games/sh2` (regenerate,
  build, self-check); `engine/tools/check.sh sh2 my_run.bk2` (any `.polls`/`.gmv`/`.bk2` ->
  MATCH or the first divergence).

## Quick start (Linux)

Download `pixelsorcery_<version>_all.deb` from the
[releases](https://github.com/nico3185/pixel_sorcery/releases) (Debian / Ubuntu, any
architecture), then:

```sh
sudo apt install ./pixelsorcery_<version>_all.deb   # the ./ makes apt read the file; it also installs
                                               # the compiler, cmake, ninja, SDL2, Python, capstone
pixelsorcery                # the build screen: finds your dumps, compiles the native ports
pixelsorcery roms ~/roms    # or link the games in a folder without the screen
pixelsorcery play sh2       # play a built title (pixelsorcery play lists them)
```

Everything it makes stays in `~/.local/share/pixelsorcery`. Native ports only (SHCD included: the native Mega CD);
the emulator core is not in the package, so there is no self-check against the original.

## Quick start (Windows)

Download `PixelSorcery-<version>-windows.exe` from the
[releases](https://github.com/nico3185/pixel_sorcery/releases) (Windows 10/11, 64-bit) and run it.

![The PixelSorcery window on Windows](img/windows-app.png)

- **First run:** it unpacks itself into `%LOCALAPPDATA%\PixelSorcery`, installs the compiler
  toolchain once (MSYS2 with MinGW64: gcc, cmake, ninja, SDL2, Python; about 600 MB from MSYS2's
  servers, in its own window) and adds PixelSorcery to the Start menu.
- **Build games…:** choose the folder holding your own dumps (any file names: they are recognised by
  checksum; zips too). Tick the games and press **Build selected**: each game's code is recompiled
  to C and compiled for your PC (a few minutes per game the first time).
- **Your games:** a card per built game: **Play**. **Controller…** maps your gamepad (A B C START
  X Y Z, rewind, fast forward). **Collections** opens a cartridge shelf of your built games.
- **Share last session or crash report…** (on a card): after you read and accept the consent text, it sends
  the latest session and includes a minimal crash marker if that run crashed.

Mega CD titles need your console's BIOS (`scd_us.bin`, `scd_eu.bin` or `scd_jp.bin`) in
`%APPDATA%\PixelSorcery\bios`. The same window runs on macOS and Linux from a clone:
`python3 engine/tools/gui/pixelsorcery_gui.py`.

**TUTORIAL.md** explains every tool: decompiling (static analysis + traced coverage),
recompiling, verifying side by side, the Mega CD disc builder and relocator.

## Layout

| Path | What |
|---|---|
| `engine/tools/recompiler/` | Analyzer, 68000 -> C generator, seeds, jump tables |
| `engine/tools/z80recomp/` | Z80 driver -> C |
| `engine/tools/trace_runner/` | GPGX tracer: coverage, ROM use, traps |
| `engine/tools/megacd/` | Mega CD disc builder, loader, relocator, game-select menu |
| `engine/src/` | Native runtime (video, sound, I/O, menus, sessions) + GPGX backend |
| `engine/ext/Genesis-Plus-GX/` | Submodule: the reference (oracle) and the reference player |
| `engine/ext/beetle-ngp/`, `engine/ext/mgba/` | Submodules: the references of the Neo Geo Pocket and Game Boy Advance work |
| `games/<code>/` | Per game: `recomp.json` (addresses, seeds, hooks), audio driver, glue |

## Licence

- **PixelSorcery's own code: [PolyForm Noncommercial 1.0.0](LICENSE).** Use, study, change
  and share it for any non-commercial purpose; no commercial use.
- **The engine started as a fork of [sp00nznet/genrecomp](https://github.com/sp00nznet/genrecomp)**,
  whose code stays under its MIT licence (`engine/LICENSE`).
- **Genesis Plus GX** (submodule, oracle builds only): its own non-commercial licence.
- **The games are not included and not covered by any of these licences.** Built ports,
  apps and discs contain code translated from your ROMs: play them yourself, never share or
  sell them.
- Third-party components, credits and trademarks: `NOTICE`.

---

[![Listed on PlayPorted](https://playported.com/badge.svg)](https://playported.com/ports/1220-castle-of-illusion-starring-mickey-mouse/)

Our games on PlayPorted: [sh1](https://playported.com/ports/1216-sonic-the-hedgehog/) · [sh2](https://playported.com/ports/1217-sonic-the-hedgehog-2/) · [sh3](https://playported.com/ports/1218-sonic-the-hedgehog-3/) · [shk](https://playported.com/ports/1219-sonic-knuckles/) · [coi](https://playported.com/ports/1220-castle-of-illusion-starring-mickey-mouse/) · [qs](https://playported.com/ports/1221-quackshot-starring-donald-duck/) · [woi](https://playported.com/ports/1222-world-of-illusion-starring-mickey-mouse-and-donald-duck/).

Watch the series on YouTube: [Pixel Sorcery](https://www.youtube.com/@nico3185) - how the native ports are made, game by game.
