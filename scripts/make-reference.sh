#!/bin/bash
# Makes the pictures in tests/reference by running the Windows builds of the triangle and the cube on Mullion.
# References must come from another Direct3D 12 implementation than ours. Never make them from our own output.
set -euo pipefail
cd "$(dirname "$0")/.."
scripts/build-windows-tests.sh
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
export IRONVEIL_HOME="$PWD/build/reference-home"
mkdir -p "$IRONVEIL_HOME"
ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"
mkdir -p tests/reference

run() { # <program> <arguments>
  local program="$1" log="build/reference-$1.log"
  shift
  app/.build/debug/ironveil-cli run --env WINEDEBUG=+loaddll --share "$PWD" "build/windows-tests/$program.exe" \
    --shaders 'G:\tests\shaders\compiled' "$@" >"$log" 2>&1 || { grep -av loaddll "$log" | tail -20; exit 1; }
  grep -aqE 'winemetal\.dll" at [0-9A-F]+: builtin' "$log" || { echo "$program did not run on Mullion"; exit 1; }
  grep -aE '^(PASS|FAIL|frames|DONE)' "$log"
}
run triangle --frames 90 --resize --save 'G:\build\reference.bmp'
sips -s format png build/reference.bmp --out tests/reference/triangle.png >/dev/null
run cube --frames 150 --save 'G:\build\reference-cube'
for i in 1 2 3; do sips -s format png "build/reference-cube-$i.bmp" --out "tests/reference/cube-$i.png" >/dev/null; done
rm build/reference*.bmp
ls tests/reference
