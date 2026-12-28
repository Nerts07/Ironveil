#!/bin/bash
# Runs a Windows program on our own DLLs in Wine, with Metal validation on.
# Usage: check_wine.sh build|triangle|cube|test|scene_test|compute_test|draw_test|basics_test|memory_test|d3d11on12_test|d3d11|light|close FOLDER_WITH_NATIVE_TESTS [seconds]    (default 8). Status 2: no Wine here
#   build      makes the .exe and .dll files. The others need it to have run
#   triangle   draws, resizes, and compares the back buffer and the real window with what they must show
#   cube       draws the textured cube and compares three back buffers and the real window with the reference
#   test       the checks of d3d12_test, as a Windows program. The same for the others that end with _test
#   d3d11on12_test  the checks of our d3d11.dll, which passes normal Direct3D 11 on to Mullion
#   d3d11      a whole Direct3D 11 program, beside our engine and through our d3d11.dll
#   light      draws into back buffers with amounts of light, and compares the real window with what it must show
#   close      draws with 10 bits for each colour, and asks the program to close its window, as the red button does
# With dxbc- before it, a program takes its shaders in the older format.
set -uo pipefail
name="$1"; case="${1#dxbc-}"; native="$2"; seconds="${3:-8}"
cd "$(dirname "$0")/../.."
runtime="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}/runtimes/$(plutil -extract id raw -o - runtime/manifest.json)"
[ -x "$runtime/wine/bin/wine" ] && [ -x app/.build/debug/ironveil-cli ] || { echo "Wine or ironveil-cli is missing"; exit 2; }

if [ "$case" = build ]; then
  scripts/build-wine.sh >build/wine-build-engine.log 2>&1 & engine=$!
  scripts/build-windows-tests.sh >build/wine-build-tests.log 2>&1 & programs=$!
  wait "$engine" || { cat build/wine-build-engine.log; exit 1; }
  wait "$programs" || { cat build/wine-build-tests.log; exit 1; }
  exit 0
fi

log="$native/wine-$name.log"; picture="build/engine-$name.bmp"; snapshot="$PWD/build/engine-$name.png"
rm -f "$log" "$picture" "$snapshot" build/engine-test/"$name"/home/games/*/logs/wine.log
fail() { echo "FAIL $1"; grep -avE 'loaddll|VK_|mvk' "$log" | tail -40; exit 1; }
common=(IRONVEIL_LOG=info MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1 MTL_DEBUG_LAYER_WARNING_MODE=assert "IRONVEIL_SNAPSHOT=$snapshot")
[ "$case" = "$name" ] || common+=(IRONVEIL_TEST_DXBC=1)
export ENGINE_FOLDER="$name"
shaders=(--shaders 'G:\tests\shaders\compiled')

case "$case" in
triangle)
  scripts/run-on-engine.sh "${common[@]}" triangle.exe "${shaders[@]}" --seconds "$seconds" --resize --save "G:\\build\\engine-$case.bmp" >"$log" 2>&1 || fail "the program ended with status $?"
  [ "$(grep -ac '^PASS picture' "$log")" = 2 ] || fail "the picture was not checked twice"
  "$native/compare_images" tests/reference/triangle.png "$picture" || fail "the picture is not the reference"
  "$native/check_snapshot" "$snapshot" || fail "the window does not show the picture"
  # Faster than the display means that nothing reaches it, and slower that something is wrong.
  fps=$(sed -n 's/.*fps=\([0-9]*\).*/\1/p' "$log")
  [ "$fps" -ge 50 ] && [ "$fps" -le 65 ] || fail "$fps frames per second on a display with 60"
  ;;
cube)
  rm -f "build/engine-$name"-*.bmp
  scripts/run-on-engine.sh "${common[@]}" cube.exe "${shaders[@]}" --seconds "$seconds" --save "G:\\build\\engine-$name" >"$log" 2>&1 || fail "the program ended with status $?"
  for i in 1 2 3; do "$native/compare_images" "tests/reference/cube-$i.png" "build/engine-$name-$i.bmp" || fail "picture $i is not the reference"; done
  "$native/check_snapshot" "$snapshot" tests/reference/cube-1.png || fail "the window does not show the scene"
  fps=$(sed -n 's/.*fps=\([0-9]*\).*/\1/p' "$log")
  [ "$fps" -ge 50 ] && [ "$fps" -le 65 ] || fail "$fps frames per second on a display with 60"
  ;;
d3d11on12_test)
  scripts/run-on-engine.sh "${common[@]}" d3d11on12_test.exe >"$log" 2>&1 || fail "the program ended with status $?"
  ;;
d3d11)
  # Mullion draws this one. Metal has warnings for it, which count as mistakes only for our own engine.
  scripts/run-on-engine.sh IRONVEIL_LOG=info MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1 d3d11_triangle.exe --seconds 4 --resize >"$log" 2>&1 || fail "the program ended with status $?"
  [ "$(grep -ac '^PASS pixels' "$log")" = 2 ] || fail "the picture was not checked twice"
  ;;
*test)
  scripts/run-on-engine.sh "${common[@]}" "d3d12_$case.exe" >"$log" 2>&1 || fail "the program ended with status $?"
  ;;
light)
  scripts/run-on-engine.sh "${common[@]}" triangle.exe "${shaders[@]}" --seconds 3 --format light >"$log" 2>&1 || fail "the program ended with status $?"
  "$native/check_snapshot" "$snapshot" --light || fail "the window does not show the picture"
  ;;
close)
  scripts/run-on-engine.sh "${common[@]}" triangle.exe "${shaders[@]}" --format fine >"$log" 2>&1 & program=$!
  # Wait until the window shows the picture. The snapshot is taken after 60 frames.
  for _ in $(seq 1 150); do
    grep -aqs 'saved a snapshot' build/engine-test/close/home/games/*/logs/wine.log && break
    sleep 0.2
  done
  "$native/check_snapshot" "$snapshot" || { kill "$program"; fail "the window does not show the picture"; }
  # Windows' own way to ask a program to close, sent inside the same Windows drive.
  prefix=$(echo build/engine-test/close/home/games/*/prefix)
  WINEPREFIX="$PWD/$prefix" WINEDEBUG=-all "$runtime/wine/bin/wine" taskkill /im triangle.exe >/dev/null 2>&1
  wait "$program" || fail "the program ended with status $? after it was asked to close"
  [ "$(sed -n 's/^frames=\([0-9]*\).*/\1/p' "$log")" -ge 60 ] || fail "the program closed before it drew"
  ;;
esac

grep -aq '^DONE' "$log" || fail "the program did not finish"
[ "$case" = "$name" ] || grep -aq 'uses DXBC shaders' "$log" || fail "no shader was DXBC"
dlls=(d3d12 dxgi ironveil)
[[ "$case" = *_test ]] && dlls=(d3d12 ironveil)  # these have no window, so they never need DXGI
[[ "$case" = d3d11* ]] && dlls=(d3d11 dxgi ironveil)
for dll in "${dlls[@]}"; do
  grep -aqiE "Loaded L\"G:[^\"]*engine-test[^\"]*\\\\$dll\.dll\" at [0-9A-F]+: native" "$log" || fail "our $dll.dll was not loaded"
done
if [[ "$case" = d3d11* ]]; then
  grep -aqiE 'Loaded .*winemetal\.dll' "$log" || fail "normal Direct3D 11 did not reach Mullion"
  grep -aqiE 'Loaded .*d3d12core\.dll' "$log" && fail "Mullion's Direct3D 12 was loaded, too"
else
  grep -aqiE 'Loaded .*(winemetal|d3d12core)\.dll' "$log" && fail "Mullion was loaded too"
fi
grep -aq 'Metal API Validation Enabled' "$log" || fail "Metal's API validation was not on"
grep -aqE 'failed assertion' "$log" && fail "Metal reported a problem"
[[ "$case" = *test ]] || { grep -aE '^ironveil: (warn|error)' "$log" && fail "the engine logged a problem"; }
grep -aE '^(frames|DONE)' "$log" | tr -d '\r'
exit 0
