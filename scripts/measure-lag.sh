#!/bin/bash
# Measures how long a key press takes to reach the screen, with tests/windows/input_lag.cpp in place of a game.
# Usage: scripts/measure-lag.sh [name of a row]...    Without names, the main rows, one after another: about a minute.
#   LAG_SECONDS=8           for each row
#   LAG_SKIP=4              so many of them do not count, because a game with several threads takes a while to settle
#   LAG_LIBRARY=<dylib>     our library that shortens the way to the screen. Empty: measure without it
#   LAG_PIXELS=1            also proves by their colour that the pictures are counted right
#   LAG_SCREEN=1            also watches the middle of the window on the screen, as a second opinion
#   LAG_ENV="A=1 B=2"       more variables for the game
# Its small window stays on top in a corner. Leave the Mac alone while it runs, because other work changes the times.
set -euo pipefail
cd "$(dirname "$0")/.."
seconds="${LAG_SECONDS:-8}" skip="${LAG_SKIP:-4}"
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
out="$PWD/build/lag"
export IRONVEIL_HOME="$out/home"
mkdir -p "$IRONVEIL_HOME" build/windows-tests
ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"
game="$PWD/build/windows-tests/input_lag.exe"
[ "$game" -nt tests/windows/input_lag.cpp ] ||
  x86_64-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -static -mwindows tests/windows/input_lag.cpp -o "$game" \
    -ld3d11 -ld3d12 -ldxgi -ld3dcompiler_47 -ldxguid -luuid
[ "$out/lag_probe.dylib" -nt tests/tools/lag_probe.m ] || {
  xcrun clang -Os -Wall -Wextra -fobjc-arc -arch x86_64 -arch arm64 -mmacosx-version-min=15.0 -dynamiclib -install_name lag_probe.dylib \
    tests/tools/lag_probe.m -framework AppKit -framework Metal -framework QuartzCore -o "$out/lag_probe.dylib"
  codesign --force --sign - "$out/lag_probe.dylib" 2>/dev/null
}
[ "$out/screen_watch" -nt tests/tools/screen_watch.m ] ||
  xcrun clang -Os -Wall -Wextra -fobjc-arc -mmacosx-version-min=15.0 tests/tools/screen_watch.m -framework Foundation \
    -framework ScreenCaptureKit -framework CoreMedia -framework CoreVideo -framework CoreGraphics -o "$out/screen_watch"
cli=app/.build/debug/ironveil-cli

row() { # <name> <frame cap> <options of the game>...
  local name="$1" cap="$2" pair extra=()
  shift 2
  for pair in ${LAG_ENV:-}; do extra+=(--env "$pair"); done
  [ -z "${LAG_PIXELS:-}" ] || extra+=(--env LAG_PROBE_PIXELS=1)
  rm -f "$out/$name".{game,probe,screen} "$IRONVEIL_HOME"/games/*/prefix/drive_c/lag.txt
  local watch=
  if [ -n "${LAG_SCREEN:-}" ]; then "$out/screen_watch" "$out/$name.screen" 178 180 $((seconds + 5)) & watch=$!; fi
  "$cli" run --fps "$cap" --env "DYLD_INSERT_LIBRARIES=${LAG_LIBRARY:+$LAG_LIBRARY:}$out/lag_probe.dylib" --env "LAG_PROBE=$out/$name.probe" \
    ${extra[@]+"${extra[@]}"} "$game" "$@" --seconds "$seconds" --out 'C:\lag.txt' >"$out/$name.log" 2>&1 || { echo "FAIL $name, see $out/$name.log"; failed=1; return 0; }
  [ -z "$watch" ] || wait "$watch" || true
  cp "$IRONVEIL_HOME"/games/*/prefix/drive_c/lag.txt "$out/$name.game"
  python3 tests/tools/input_lag.py "$name" "$skip" "$out/$name.game" "$out/$name.probe" ${watch:+"$out/$name.screen"} || failed=1
}

known() { # <name>    the kinds of games
  case "$1" in
    dx12) row "$1" 60 --api d3d12 --cpu 3 ;;                                        # a small game that is much faster than the display
    dx11) row "$1" 60 --api d3d11 --cpu 3 ;;
    dx11-old) row "$1" 60 --api d3d11 --cpu 3 --old ;;                              # with an old swap chain
    dx12-unreal) row "$1" 60 --api d3d12 --cpu 9 --threads 3 --gpu 60 --fence ;;    # three threads
    dx11-unity) row "$1" 60 --api d3d11 --cpu 5 --threads 2 --gpu 60 ;;             # two threads
    dx12-busy) row "$1" 60 --api d3d12 --cpu 9 --threads 3 --gpu 5000 --fence ;;     # too much for the graphics chip
    dx11-busy) row "$1" 60 --api d3d11 --cpu 4 --gpu 5000 ;;
    dx12-overloaded) row "$1" 60 --api d3d12 --cpu 12 --threads 3 --gpu 14000 --fence ;;   # as a large game on a small Mac
    dx11-overloaded) row "$1" 60 --api d3d11 --cpu 6 --gpu 14000 ;;
    dx12-waitable) row "$1" 60 --api d3d12 --cpu 3 --latency 1 ;;                   # the game limits its own queue
    dx11-window-thread) row "$1" 60 --api d3d11 --cpu 3 --window-thread ;;          # input on a thread of its own
    dx12-30) row "$1" 30 --api d3d12 --cpu 3 ;;                                     # the cap for a long battery life
    dx12-nocap) row "$1" off --api d3d12 --cpu 3 ;;
    dx11-nocap) row "$1" off --api d3d11 --cpu 3 ;;
    dx12-novsync) row "$1" off --api d3d12 --cpu 3 --no-vsync ;;
    dx12-full) row "$1" 60 --api d3d12 --cpu 3 --fullscreen ;;
    dx11-full) row "$1" 60 --api d3d11 --cpu 3 --fullscreen ;;
    *) echo "no row is called $1" >&2; return 1 ;;
  esac
}
[ $# -gt 0 ] || set -- dx12 dx11 dx11-old dx12-unreal dx11-unity dx12-busy dx11-busy
failed=0
for name in "$@"; do known "$name"; done
exit "$failed"
