#!/bin/bash
# Compares speed, CPU and power of real games, one at a time: the Unity game as a native Mac app, as DX11 and as DX12,
# and Celeste 64. Takes about two minutes. GPU power is for the whole Mac, so leave it alone while this runs.
# Usage: scripts/measure-games.sh [seconds for each row]    (default 12)
set -euo pipefail
cd "$(dirname "$0")/.."
seconds="${1:-12}"
clang -O2 -Wall tests/tools/energy.c -framework CoreFoundation -lIOReport -o build/energy

# <processes> as a pattern: every process of the game, and Wine's own for a Windows game.
cpu() { ps -axo time=,command= | { grep -E "$1" || true; } |
  awk '!/grep|ironveil-cli|\/bin\/bash/ { split($1, t, ":"); total += t[1] * 60 + t[2] } END { printf "%.2f", total }'; }
pids() { ps -axo pid=,command= | { grep -E "$1" || true; } | awk '!/grep|ironveil-cli|\/bin\/bash/ { print $1 }'; }

row() { # <label> <seconds before measuring> <processes>
  local c0 c1 watts
  sleep "$2"
  c0=$(cpu "$3")
  # shellcheck disable=SC2046  # one argument for each process
  watts=$(build/energy "$seconds" $(pids "$3"))
  c1=$(cpu "$3")
  awk -v l="$1" -v c0="$c0" -v c1="$c1" -v t="$seconds" -v w="$watts" 'BEGIN { split(w, p, " ")
    printf "%-22s CPU %5.1f%% of one core, %.2f W   GPU %.2f W", l, (c1 - c0) / t * 100, p[1], p[2] }'
}

wine='bin/wineserver|Ironveil Arena.exe|Celeste64.exe|play_keys.exe|C:.windows'
row "idle" 1 "$wine"; echo

out="$PWD/build/arena-test/mac"; rm -rf "$out"; mkdir -p "$out"
"build/arena-mac/Ironveil Arena.app/Contents/MacOS/Ironveil Arena" -screen-fullscreen 0 -screen-width 1280 \
  -screen-height 720 -autoplay -seconds $((seconds + 10)) -report "$out" -logFile "$out/unity.log" >/dev/null 2>&1 & job=$!
row "Unity, native Mac" 7 'Ironveil Arena.app/Contents/MacOS'
wait $job; grep -oE 'fps=[0-9.]+ median=[0-9.]+ms p99=[0-9.]+ms' "$out/report.txt" | tail -1 | sed 's/^/   /'

for api in d3d11 d3d12; do
  scripts/run-unity-test.sh $api $((seconds + 12)) >build/measure.txt 2>&1 & job=$!
  row "Unity, $api" 11 "$wine"
  wait $job; grep -oE 'fps=[0-9.]+ median=[0-9.]+ms p99=[0-9.]+ms' build/measure.txt | tail -1 | sed 's/^/   /'
done

CELESTE_OUT=celeste-measure scripts/run-celeste64.sh $((seconds + 46)) 1:0 >build/measure.txt 2>&1 & job=$!
row "Celeste 64, DX12" 44 "$wine"
wait $job; python3 tests/tools/hud_stats.py build/celeste-measure/wine.log 40 | grep -oE 'fps=[0-9.]+ median=[0-9.]+ms p99=[0-9.]+ms' | sed 's/^/   /'
