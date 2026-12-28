#!/bin/bash
# Runs the Unity test game through the app's own code. Reports and pictures go to build/arena-test/<api>.
# Usage: scripts/run-unity-test.sh d3d11|d3d12 [seconds] [frame cap] [NAME=VALUE for the game]...    (default 600 seconds, cap 60)
# ARENA_ENGINE=ironveil runs the DX12 version on our own engine instead of Mullion. Reports are then in build/arena-test/d3d12-ironveil.
set -euo pipefail
cd "$(dirname "$0")/.."
api="$1"; seconds="${2:-600}"; cap="${3:-60}"
shift $(($# > 3 ? 3 : $#))
engine="${ARENA_ENGINE:-mullion}" game=build/arena extra=()
for pair in "$@"; do extra+=(--env "$pair"); done
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
out="$PWD/build/arena-test/$api"
if [ "$engine" = ironveil ]; then
  [ "$api" = d3d12 ] || { echo "our engine has only Direct3D 12" >&2; exit 1; }
  # Unity's DX12 renderer asks d3d11.dll for a Direct3D 11 device on top of ours, and stops with an error box without one.
  [ -f build/wine/d3d11.dll ] || { echo "Unity needs a D3D11On12 device, which our engine does not have yet. See docs/STATUS.md" >&2; exit 2; }
  out="$out-ironveil" game=build/arena-engine
  rm -rf "$game"
  cp -cR build/arena "$game"
  cp -c build/wine/* "$game"/  # Windows looks beside the .exe first
  extra+=(--env "WINEDLLOVERRIDES=d3d11,d3d12,dxgi=n" --env "IRONVEIL_SNAPSHOT=$out/window.png")
fi
export IRONVEIL_HOME="$out/home"
rm -rf "$out"
mkdir -p "$IRONVEIL_HOME"
ln -s "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -s "$real/templates" "$IRONVEIL_HOME/templates"

status=0
app/.build/debug/ironveil-cli run --fps "$cap" --env WINEDEBUG=+loaddll ${extra[@]+"${extra[@]}"} "$game/Ironveil Arena.exe" \
  "-force-$api" -screen-fullscreen 0 -screen-width 1280 -screen-height 720 \
  ${ARENA_AT:+-at "$ARENA_AT"} -autoplay -seconds "$seconds" -report 'C:\report' -logFile 'C:\report\unity.log' >"$out/wine.log" 2>&1 || status=$?
cp -R "$IRONVEIL_HOME"/games/*/prefix/drive_c/report/. "$out/" 2>/dev/null || true
cp -R "$IRONVEIL_HOME"/games/*/prefix/drive_c/ironveil/logs "$out/mullion-logs" 2>/dev/null || true
echo "$api on $engine: exit status $status"
grep -E '^(api|RESULT|DONE|ERROR)' "$out/report.txt" | head -20
grep -oE '[A-Za-z0-9_]*(d3d1[12]|d3d12core|dxgi|winemetal|ironveil)\.dll" at [0-9A-F]+: [a-z]+' "$out/wine.log" | sed 's/ at [0-9A-F]*//' | sort -u | tr '\n' ' '
echo
grep -q '^DONE' "$out/report.txt" && [ "$status" = 0 ]
