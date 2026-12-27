#!/bin/bash
# Runs the triangle with Metal validation on. Usage: check_triangle.sh draws|converted|notices_mistakes PROGRAM OUTPUT_FOLDER
set -uo pipefail
case="$1"; program="$2"; log="$3/triangle-$1.log"
export MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1
export MTL_DEBUG_LAYER_ERROR_MODE=assert MTL_DEBUG_LAYER_WARNING_MODE=assert  # warnings are ignored by default

fail() { echo "FAIL $1"; cat "$log"; exit 1; }

if [ "$case" != notices_mistakes ]; then
  options=()
  [ "$case" = converted ] && options=(--dxil)
  "$program" ${options[@]+"${options[@]}"} --frames 120 --save "$3/triangle-$case.png" >"$log" 2>&1 ||
    fail "the program ended with status $?"
  if [ "$case" = converted ]; then
    grep -q '^converted triangle.vertex.dxil.*function vertex_main' "$log" || fail "the vertex shader was not converted"
    grep -q '^converted triangle.pixel.dxil.*function pixel_main' "$log" || fail "the pixel shader was not converted"
  fi
  grep -q 'Metal API Validation Enabled' "$log" || fail "Metal's API validation was not on"
  grep -q 'Metal GPU Validation Enabled' "$log" || fail "Metal's shader validation was not on"
  grep -q '^PASS picture' "$log" || fail "the picture was not checked"
  grep -v 'Validation Enabled' "$log" | grep -iE 'error|warning|invalid|assert' && fail "Metal reported a problem"
else
  "$program" --frames 3 --wrong-format >"$log" 2>&1 && fail "a pipeline with the wrong format was accepted"
  grep -qi 'pixelFormat' "$log" || fail "it stopped, but not because of the wrong format"
fi
grep -E '^(converted|drawing|PASS|DONE)|failed assertion' "$log"
exit 0
