#!/bin/bash
# Compares frame rate, CPU time and power for each frame cap, using the DX12 test program. Takes about a minute.
# CPU numbers are for the game alone. GPU power is for the whole Mac, so leave it alone and compare with "idle".
# Usage: scripts/measure-power.sh [seconds for each row]    (default 8)
set -euo pipefail
cd "$(dirname "$0")/.."
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
export IRONVEIL_HOME="$PWD/build/power-test"
seconds="${1:-8}"
cli=app/.build/debug/ironveil-cli
mkdir -p "$IRONVEIL_HOME"
ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"
clang -O2 -Wall tests/tools/energy.c -framework CoreFoundation -lIOReport -o build/energy

# CPU seconds used so far by Wine and the test program.
cpu() {
  ps -axo time=,command= | awk '/bin\/wineserver|d3d12_triangle|C:.windows/ && !/awk|ironveil-cli/ {
    split($1, t, ":"); total += t[1] * 60 + t[2] } END { printf "%.2f", total }'
}

row() { # <label> [run options, or nothing for an idle Mac]
  local label="$1" pid="" c0 c1 fps="-" watts
  shift
  if [ $# -gt 0 ]; then
    "$cli" run "$@" build/windows-tests/d3d12_triangle.exe --seconds $((seconds + 4)) --no-vsync >build/power.log 2>&1 &
    pid=$!
    sleep 5  # leave starting and shader conversion out of the numbers
  fi
  c0=$(cpu)
  # shellcheck disable=SC2046  # one argument for each process
  watts=$(build/energy "$seconds" $(pgrep -f 'bin/wineserver|G:.d3d12_triangle|C:.windows' || true))
  c1=$(cpu)
  if [ -n "$pid" ]; then
    wait "$pid"
    fps=$(sed -n 's/.*fps=//p' build/power.log | tr -d '\r')
  fi
  awk -v l="$label" -v f="$fps" -v c0="$c0" -v c1="$c1" -v t="$seconds" -v w="$watts" 'BEGIN {
    split(w, p, " ")
    printf "%-14s %7s fps   CPU %5.1f%% of one core, %.2f W   GPU %.2f W\n", l, f, (c1 - c0) / t * 100, p[1], p[2] }'
}

row "idle"
row "cap 30" --fps 30
row "cap 60" --fps 60
row "match display" --fps off
