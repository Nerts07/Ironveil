#!/bin/bash
# Plays Celeste 64 through the app's own code, with keys sent by tests/windows/play_keys.cpp.
# Usage: scripts/run-celeste64.sh [seconds] [frames to save, first:count] [NAME=VALUE for the game]...
# See docs/ENVIRONMENT.md for how to get the game. It is not part of this repository.
set -euo pipefail
cd "$(dirname "$0")/.."
seconds="${1:-600}"; frames="${2:-1500:1}"
shift $(($# > 2 ? 2 : $#))
# The game's own shader files are wrong on Windows (see docs/STATUS.md). celeste64-fixed has the corrected ones.
game="build/games/${CELESTE_GAME:-celeste64-fixed}"
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
out="$PWD/build/${CELESTE_OUT:-celeste-test}"
export IRONVEIL_HOME="$out/home"
rm -rf "$out"
mkdir -p "$IRONVEIL_HOME"
ln -s "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -s "$real/templates" "$IRONVEIL_HOME/templates"
cp -n build/windows-tests/play_keys.exe "$game"/ || true
extra=()
for pair in "$@"; do extra+=(--env "$pair"); done

status=0
app/.build/debug/ironveil-cli run --env WINEDEBUG=+loaddll --env MTL_HUD_ENABLED=1 --env MTL_HUD_LOG_ENABLED=1 \
  --env "MULLION_D3D12_DUMP_FRAMES=$frames" ${extra[@]+"${extra[@]}"} \
  "$game"/play_keys.exe 'G:\Celeste64.exe' "$seconds" 14,19,24,29,34 >"$out/wine.log" 2>&1 || status=$?
echo "celeste64: exit status $status"
grep -a '^PLAY' "$out/wine.log" | tr -d '\r' | (head -5; echo ...; tail -2)
grep -aoE '[A-Za-z0-9_]*(d3d11|d3d12|d3d12core|dxgi|winemetal|vulkan-1|opengl32)\.dll" at [0-9A-F]+: [a-z]+' "$out/wine.log" |
  sed 's/ at [0-9A-F]*//' | sort -u | tr '\n' ' '
echo
for frame in "$IRONVEIL_HOME"/games/*/prefix/drive_c/ironveil/logs/*.frame; do
  [ -f "$frame" ] && python3 tests/tools/frame_to_png.py "$frame" "$out/$(basename "$frame" .frame).png"
done
[ "$status" = 0 ]
