#!/bin/bash
# Plays Celeste 64 through the app's own code, with keys sent by tests/windows/play_keys.cpp.
# Usage: scripts/run-celeste64.sh [seconds] [frames to save, first:count] [NAME=VALUE for the game]...
# CELESTE_KEYS are the times of the confirm key. She starts to run 8 seconds after the last one.
# CELESTE_ENGINE=ironveil runs it on our own engine instead of Mullion. The picture is then that of the window.
# See docs/ENVIRONMENT.md for how to get the game. It is not part of this repository.
set -euo pipefail
cd "$(dirname "$0")/.."
seconds="${1:-600}"; frames="${2:-1500:1}"
shift $(($# > 2 ? 2 : $#))
# The game's own shader files are wrong on Windows (see docs/STATUS.md). celeste64-fixed has the corrected ones.
# Our engine takes only DXIL shaders, which celeste64-dxil has.
engine="${CELESTE_ENGINE:-mullion}"
if [ "$engine" = ironveil ]; then default=celeste64-engine; else default=celeste64-fixed; fi
game="build/games/${CELESTE_GAME:-$default}"
if [ "$engine" = ironveil ]; then
  [ -d "$game" ] || cp -cR build/games/celeste64-dxil "$game"
  cp -c build/wine/* "$game"/  # Windows looks beside the .exe first
fi
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
out="$PWD/build/${CELESTE_OUT:-celeste-test}"
export IRONVEIL_HOME="$out/home"
rm -rf "$out"
mkdir -p "$IRONVEIL_HOME"
ln -s "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -s "$real/templates" "$IRONVEIL_HOME/templates"
cp -c build/windows-tests/play_keys.exe "$game"/
extra=()
if [ "$engine" = ironveil ]; then
  extra+=(--env "WINEDLLOVERRIDES=d3d11,dxgi=n,b;d3d12=n" --env "IRONVEIL_SNAPSHOT=$out/window.png" --env "IRONVEIL_SNAPSHOT_FRAME=${frames%%:*}")
fi
for pair in "$@"; do extra+=(--env "$pair"); done

status=0
app/.build/debug/ironveil-cli run --env WINEDEBUG=+loaddll --env MTL_HUD_ENABLED=1 --env MTL_HUD_LOG_ENABLED=1 \
  --env "MULLION_D3D12_DUMP_FRAMES=$frames" ${extra[@]+"${extra[@]}"} \
  "$game"/play_keys.exe 'G:\Celeste64.exe' "$seconds" "${CELESTE_KEYS:-14,19,24,29,34}" >"$out/wine.log" 2>&1 || status=$?
echo "celeste64: exit status $status"
grep -a '^PLAY' "$out/wine.log" | tr -d '\r' | (head -5; echo ...; tail -2)
grep -aoE '[A-Za-z0-9_]*(d3d11|d3d12|d3d12core|dxgi|ironveil|winemetal|vulkan-1|opengl32)\.dll" at [0-9A-F]+: [a-z]+' "$out/wine.log" |
  sed 's/ at [0-9A-F]*//' | sort -u | tr '\n' ' '
echo
for frame in "$IRONVEIL_HOME"/games/*/prefix/drive_c/ironveil/logs/*.frame; do
  [ -f "$frame" ] && python3 tests/tools/frame_to_png.py "$frame" "$out/$(basename "$frame" .frame).png"
done
[ "$status" = 0 ]
