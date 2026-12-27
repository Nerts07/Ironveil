#!/bin/bash
# Makes tests/reference/triangle.png by running the Windows build of the triangle on Mullion.
# The reference must come from another Direct3D 12 implementation than ours. Never make it from our own output.
set -euo pipefail
cd "$(dirname "$0")/.."
scripts/build-windows-tests.sh
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
export IRONVEIL_HOME="$PWD/build/reference-home"
mkdir -p "$IRONVEIL_HOME"
ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"
app/.build/debug/ironveil-cli run --env WINEDEBUG=+loaddll --share "$PWD" build/windows-tests/triangle.exe \
  --shaders 'G:\tests\shaders\compiled' --frames 90 --resize --save 'G:\build\reference.bmp' >build/reference.log 2>&1 ||
  { grep -av loaddll build/reference.log | tail -20; exit 1; }
grep -aE '^(Direct3D|PASS|FAIL|frames|DONE)' build/reference.log
grep -aoE '(d3d12core|winemetal)\.dll" at [0-9A-F]+: [a-z]+' build/reference.log | sed 's/ at [0-9A-F]*//' | sort -u
mkdir -p tests/reference
sips -s format png build/reference.bmp --out tests/reference/triangle.png >/dev/null
echo "wrote tests/reference/triangle.png"
