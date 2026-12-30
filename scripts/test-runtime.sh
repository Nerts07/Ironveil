#!/bin/bash
# Runs the DX11, DX12 and 32-bit DX11 test programs through the app's own code, each in a prefix of its own and at the same time.
# Usage: scripts/test-runtime.sh [seconds]    (default 8)
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
seconds="${1:-8}"
work="$PWD/build/runtime-test"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
runtime="$real/runtimes/$(plutil -extract id raw -o - "$IRONVEIL_MANIFEST")"
mkdir -p "$work"

scripts/build-windows-tests.sh & tests_job=$!
export IRONVEIL_APP_NAME_LIBRARY="$work/app_name.dylib"
scripts/build-app-name.sh "$IRONVEIL_APP_NAME_LIBRARY"
export IRONVEIL_LESS_LAG_LIBRARY="$work/less_lag.dylib"
scripts/build-less-lag.sh "$IRONVEIL_LESS_LAG_LIBRARY"
export IRONVEIL_KEEP_MODE_LIBRARY="$work/keep_mode.dylib"
scripts/build-keep-mode.sh "$IRONVEIL_KEEP_MODE_LIBRARY"
export IRONVEIL_BUNDLE_GL_LIBRARY="$work/bundle_gl.dylib"
scripts/build-bundle-gl.sh "$IRONVEIL_BUNDLE_GL_LIBRARY"
swift build --package-path app --product ironveil-cli >"$work/build.log" 2>&1 || { cat "$work/build.log"; exit 1; }
wait "$tests_job"
cli="$(swift build --package-path app --show-bin-path)/ironveil-cli"

run() { # <name> [arguments]
  # A home for each test, which borrows the installed runtime. The real library is never touched.
  local name="$1" home="$work/home-$1"
  shift
  rm -rf "$home"
  mkdir -p "$home"
  ln -sfn "$real/runtimes" "$home/runtimes"
  ln -sfn "$real/templates" "$home/templates"
  IRONVEIL_HOME="$home" "$cli" run --env WINEDEBUG=+loaddll --env MTL_DEBUG_LAYER=1 --env IRONVEIL_LOG=info \
    "build/windows-tests/$name.exe" "$@" >"$work/$name.log" 2>&1
}

check() { # <name> <exit status> <dll> <processor>
  local log="$work/$1.log" bad=0 dll links
  [ "$2" = 0 ] || { echo "  exit status $2"; bad=1; }
  [ "$(grep -c '^PASS pixels' "$log")" -ge 2 ] || { echo "  expected two passing pixel checks"; bad=1; }
  grep -q '^DONE' "$log" || { echo "  the program did not finish"; bad=1; }
  # winemetal.dll exists only in Mullion, and every loaded file must be byte-identical to the pinned release.
  for dll in winemetal dxgi "$3"; do
    grep -qiE "Loaded .*\\\\$dll\.dll" "$log" || { echo "  $dll.dll was not loaded"; bad=1; }
    cmp -s "$runtime/graphics/$4-windows/$dll.dll" "$runtime/wine/lib/wine/$4-windows/$dll.dll" ||
      { echo "  $dll.dll in the runtime is not Mullion's"; bad=1; }
  done
  if grep -q '^NEW PROGRAM' "$log"; then echo "  Wine's own programs were taken for installed ones"; bad=1; fi
  if grep -qiE 'failed assertion|validation error' "$log"; then echo "  Metal validation reported an error"; bad=1; fi
  grep -q 'less lag: ready' "$log" || { echo "  the library against input lag did not find its places in Wine and Mullion"; bad=1; }
  if [ "$4" = i386 ] && ! grep -q 'keep mode: ready' "$log"; then echo "  the library against the fault in Rosetta did not find its place in Wine"; bad=1; fi
  # The game may see its own drive and its own folder, and nothing else on the Mac.
  links=$(find "$work/home-$1/games"/*/prefix -type l | sed 's|.*/||' | sort | tr '\n' ' ')
  [ "$links" = "c: g: " ] || { echo "  unexpected links out of the prefix: $links"; bad=1; }
  if [ "$bad" = 0 ]; then echo "PASS $1: $(grep '^frames=' "$log")"; else echo "FAIL $1, see $log"; fi
  return "$bad"
}

# Build the shared template once, not once for every test.
"$cli" install >/dev/null
triangle=(--seconds "$seconds" --resize)
run d3d11_triangle "${triangle[@]}" & first=$!
run d3d12_triangle "${triangle[@]}" & second=$!
run d3d11_triangle_32 "${triangle[@]}" & third=$!
run sample_setup & setup=$!
run font_list & fonts=$!
run font_list_32 & fonts_32=$!
run free_code_32 & free_code=$!
run opengl_calls_32 & calls=$!
# A program in a folder like Steam's gets the name of that folder.
steam_game="$work/steamapps/common/Game 冒険 2"
mkdir -p "$steam_game" "$work/home-steam_name"
cp build/windows-tests/d3d11_triangle.exe "$steam_game/program.exe"
ln -sfn "$real/runtimes" "$work/home-steam_name/runtimes"
ln -sfn "$real/templates" "$work/home-steam_name/templates"
IRONVEIL_HOME="$work/home-steam_name" "$cli" run --share "$work" "$steam_game/program.exe" --seconds "$seconds" \
  >"$work/steam_name.log" 2>&1 & steam_name=$!
# What macOS calls the running programs. The Dock shows the name of the file, which must be the same.
: >"$work/names.log"
while kill -0 "$first" "$second" "$third" 2>/dev/null; do
  lsappinfo list | sed -nE 's|^ *bundle path="/.*/([^/]*)"$|\1|p' >>"$work/names.log"
  sleep 0.5
done
first_status=0; second_status=0; third_status=0; failed=0
wait "$first" || first_status=$?
wait "$second" || second_status=$?
wait "$third" || third_status=$?
check d3d11_triangle "$first_status" d3d11 x86_64 || failed=1
check d3d12_triangle "$second_status" d3d12 x86_64 || failed=1
check d3d11_triangle_32 "$third_status" d3d11 i386 || failed=1
if wait "$setup" && [ "$(grep '^NEW PROGRAM' "$work/sample_setup.log" | sed 's|.*/drive_c/||')" = "Games/Sample/Sample.exe" ]; then
  echo "PASS sample_setup: found the installed game and ignored its uninstaller"
else
  echo "FAIL sample_setup, see $work/sample_setup.log"
  failed=1
fi
for name in font_list:$fonts font_list_32:$fonts_32 free_code_32:$free_code opengl_calls_32:$calls; do
  if wait "${name#*:}" && grep -q '^PASS' "$work/${name%:*}.log"; then echo "PASS ${name%:*}: $(sed -n 's/^PASS //p' "$work/${name%:*}.log")"
  else echo "FAIL ${name%:*}, see $work/${name%:*}.log"; failed=1; fi
done
wait "$steam_name" || { echo "FAIL steam_name, see $work/steam_name.log"; failed=1; }
missing=
for name in "DX11 Triangle" "DX12 Triangle" "DX11 Triangle 32-bit" "Game 冒険 2"; do
  grep -qxF "$name" "$work/names.log" || missing="$missing \"$name\""
done
grep -q 'bundle gl: ready' "$work/opengl_calls_32.log" || { echo "FAIL the library for old OpenGL games did not find its places in Wine"; failed=1; }
if [ -z "$missing" ]; then echo "PASS names: macOS shows each program under its own name"
else echo "FAIL names: macOS never showed$missing, see $work/names.log"; failed=1; fi
if pgrep -f "$runtime/wine/bin/wineserver" >/dev/null; then
  echo "note: another game is running, so leftover processes were not checked"
fi
exit "$failed"
