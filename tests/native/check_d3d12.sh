#!/bin/bash
# Runs a Direct3D 12 test with Metal validation on. Usage: check_d3d12.sh [dxbc-]triangle|cube|test|scene_test|compute_test|draw_test|basics_test|memory_test FOLDER_WITH_PROGRAMS
# With dxbc- the test takes its shaders in the older format.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
case="${1#dxbc-}"; folder="$2"; log="$folder/d3d12-$1.log"; picture="$folder/d3d12-$1"
[ "$case" = "$1" ] || export IRONVEIL_TEST_DXBC=1
export MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1
export MTL_DEBUG_LAYER_ERROR_MODE=assert MTL_DEBUG_LAYER_WARNING_MODE=assert  # warnings are ignored by default

fail() { echo "FAIL $1"; cat "$log"; exit 1; }

if [ "$case" = triangle ]; then
  IRONVEIL_LOG=info "$folder/d3d12_triangle" --frames 90 --resize --save "$picture.bmp" >"$log" 2>&1 || fail "the program ended with status $?"
  [ "$(grep -c '^PASS picture' "$log")" = 2 ] || fail "the picture was not checked twice"
  # The program uses only what works, so the engine must have nothing to complain about.
  grep -E '^ironveil: (warn|error)' "$log" && fail "the engine logged a problem"
  "$folder/compare_images" "$here/../reference/triangle.png" "$picture.bmp" || fail "the picture is not the reference"
elif [ "$case" = cube ]; then
  rm -f "$picture"-*.bmp
  IRONVEIL_LOG=info "$folder/d3d12_cube" --frames 150 --save "$picture" >"$log" 2>&1 || fail "the program ended with status $?"
  grep -E '^ironveil: (warn|error)' "$log" && fail "the engine logged a problem"
  for i in 1 2 3; do
    "$folder/compare_images" "$here/../reference/cube-$i.png" "$picture-$i.bmp" || fail "picture $i is not the reference"
  done
else
  "$folder/d3d12_$case" >"$log" 2>&1 || fail "the program ended with status $?"
fi
if [ "$case" = memory_test ]; then  # shader validation gives every buffer addresses of its own, so test the normal ones, too
  MTL_SHADER_VALIDATION=0 "$folder/d3d12_$case" >"$log.plain" 2>&1 || { cat "$log.plain"; exit 1; }
  grep -q 'over the same memory have the same address' "$log.plain" || fail "the addresses were not the normal ones"
fi
if [ "$case" = draw_test ] || [ "$case" = basics_test ]; then  # with its checks on, Metal accepts pipelines that it refuses without them, as games run
  MTL_SHADER_VALIDATION=0 MTL_DEBUG_LAYER=0 "$folder/d3d12_$case" >"$log.plain" 2>&1 || { cat "$log.plain"; exit 1; }
fi
[ "$case" = "$1" ] || grep -q 'uses DXBC shaders' "$log" || fail "no shader was DXBC"
grep -q 'Metal API Validation Enabled' "$log" || fail "Metal's API validation was not on"
grep -E 'failed assertion' "$log" && fail "Metal reported a problem"
grep -E '^(PASS picture 6|PASS picture 8|frames|DONE)' "$log"
exit 0
