#!/bin/bash
# Runs the Unity test game through the app's own code. Reports and pictures go to build/arena-test/<api>.
# Usage: scripts/run-unity-test.sh d3d11|d3d12 [seconds] [frame cap]    (default 600 seconds, cap 60)
set -euo pipefail
cd "$(dirname "$0")/.."
api="$1"; seconds="${2:-600}"; cap="${3:-60}"
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
out="$PWD/build/arena-test/$api"
export IRONVEIL_HOME="$out/home"
rm -rf "$out"
mkdir -p "$IRONVEIL_HOME"
ln -s "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -s "$real/templates" "$IRONVEIL_HOME/templates"

status=0
app/.build/debug/ironveil-cli run --fps "$cap" --env WINEDEBUG=+loaddll "build/arena/Ironveil Arena.exe" \
  "-force-$api" -screen-fullscreen 0 -screen-width 1280 -screen-height 720 \
  ${ARENA_AT:+-at "$ARENA_AT"} -autoplay -seconds "$seconds" -report 'C:\report' -logFile 'C:\report\unity.log' >"$out/wine.log" 2>&1 || status=$?
cp -R "$IRONVEIL_HOME"/games/*/prefix/drive_c/report/. "$out/" 2>/dev/null || true
cp -R "$IRONVEIL_HOME"/games/*/prefix/drive_c/ironveil/logs "$out/mullion-logs" 2>/dev/null || true
echo "$api: exit status $status"
grep -E '^(api|RESULT|DONE|ERROR)' "$out/report.txt" | head -20
grep -oE '[A-Za-z0-9_]*(d3d1[12]|d3d12core|dxgi|winemetal)\.dll" at [0-9A-F]+: [a-z]+' "$out/wine.log" | sed 's/ at [0-9A-F]*//' | sort -u | tr '\n' ' '
echo
grep -q '^DONE' "$out/report.txt" && [ "$status" = 0 ]
