#!/bin/bash
# Runs games at the same time and records the Mac's state every 30 seconds.
# Usage: scripts/soak-test.sh [seconds] [unity|celeste]    (default 600 unity)
#   unity     the Unity game as DX11 and as DX12, in windows that can both be seen
#   celeste   Celeste 64 alone, because it fills the screen. macOS slows down games it hides, which spoils the numbers.
set -uo pipefail
cd "$(dirname "$0")/.."
seconds="${1:-600}"; what="${2:-unity}"
log="build/soak-$what.txt"
caffeinate -d -w $$ &  # keep the screen on, only while this script runs

jobs=()
if [ "$what" = celeste ]; then
  scripts/run-celeste64.sh "$seconds" "$((seconds * 55)):1" >build/soak-celeste64.txt 2>&1 & jobs+=($!)
else
  ARENA_AT=0,30 scripts/run-unity-test.sh d3d11 "$seconds" >build/soak-d3d11.txt 2>&1 & jobs+=($!)
  ARENA_AT=160,130 scripts/run-unity-test.sh d3d12 "$seconds" >build/soak-d3d12.txt 2>&1 & jobs+=($!)
fi
running() { local job; for job in "${jobs[@]}"; do kill -0 "$job" 2>/dev/null && return 0; done; return 1; }

echo "time  memory(MB): unity11 unity12 celeste   cpu(%): unity11 unity12 celeste   swap  battery  heat warnings" >"$log"
start=$SECONDS
while running; do
  sleep 30
  ps -axo rss=,%cpu=,command= | awk -v t=$((SECONDS - start)) '
    /Ironveil Arena.exe -force-d3d11/ && !/ironveil-cli|awk/ { m1 = $1; c1 = $2 }
    /Ironveil Arena.exe -force-d3d12/ && !/ironveil-cli|awk/ { m2 = $1; c2 = $2 }
    /Celeste64.exe/ && !/play_keys|ironveil-cli|awk/ { m3 = $1; c3 = $2 }
    END { printf "%4d  %d %d %d   %s %s %s   ", t, m1 / 1024, m2 / 1024, m3 / 1024, c1, c2, c3 }' >>"$log"
  echo "$(sysctl -n vm.swapusage | awk '{print $6}')  $(pmset -g batt | grep -oE '[0-9]+%')  $(pmset -g therm | grep -cE 'CPU_Speed_Limit *= *[0-9]?[0-9]$|warning level *= *[1-9]')" >>"$log"
done
failed=0
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
echo "failed=$failed" >>"$log"
exit $failed
