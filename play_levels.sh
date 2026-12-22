#!/bin/zsh
# play_levels.sh [--page | --text | GAME LEVEL]: play levels no play of yours has reached yet, for play coverage.
#   no arguments: a window (a tab per game, every level a coloured button, a click plays it); --page: the same
#   as a page in the browser.
#   --text: the same in the terminal - every Sonic game's levels - green played (completed), orange partly, red never; pick one by
#   number, play it, and when you finish the act the game closes and the list comes back.
#   GAME LEVEL (e.g. sh3 HCZ2): straight into that level.
# The level opens on the cartridge (the reference player, a window); play it - it closes once the act is done. The play is saved as
# games/GAME/recordings/play-level-LEVEL-<date>.polls - the scoreboard (engine/tools/megacd/disc_scoreboard.sh)
# and the disc builds take it like your other plays.
set -eu
root=${0:A:h}; py=$root/engine/.venv/bin/python
if (( $# == 2 )); then exec $py $root/engine/tools/play_levels.py play $1 $2; fi
if [[ ${1:-} != --text && ${1:-} != --page ]]; then   # the window (Tk: Homebrew's python3.13 has it), else the page
  for tkpy in /opt/homebrew/bin/python3.13 /usr/local/bin/python3.13 python3; do
    command -v $tkpy >/dev/null && $tkpy -c 'import tkinter' 2>/dev/null && exec $tkpy $root/engine/tools/play_levels_app.py
  done
fi
[[ ${1:-} == --text ]] || exec $py $root/engine/tools/play_levels.py serve   # --page: the page in the browser
shift $(( $# > 0 ))
while true; do                                  # back to the list after each level
  $py $root/engine/tools/play_levels.py list ${@:-}
  print -n "\nlevel number to play - green played, orange partly, red never (empty to stop): "; read n
  [[ -z $n ]] && exit 0
  pick=($($py -c "import json,sys; m=json.load(open('$root/build/coverage/menu.json')); g,l=m[int(sys.argv[1])-1]; print(g,l)" $n))
  $py $root/engine/tools/play_levels.py play $pick[1] $pick[2] || true
done
