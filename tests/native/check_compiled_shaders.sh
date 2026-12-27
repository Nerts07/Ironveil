#!/bin/bash
# Compiles tests/shaders again and compares the result with the files in the repository. Status 2 means DXC is missing.
set -uo pipefail
cd "$(dirname "$0")/../.."
out=build/dxil-check
rm -rf "$out"
scripts/compile-dxil.sh "$out"
status=$?
[ "$status" = 0 ] || exit "$status"
for file in tests/shaders/compiled/*.dxil; do
  cmp "$file" "$out/$(basename "$file")" || { echo "run scripts/compile-dxil.sh and commit the result"; exit 1; }
done
echo "PASS the compiled shaders match their source"
