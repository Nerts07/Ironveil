#!/bin/bash
# Compiles tests/shaders again and compares the result with the files in the repository. Status 2 means DXC is missing.
set -uo pipefail
cd "$(dirname "$0")/../.."
out=build/dxil-check
rm -rf "$out"
scripts/compile-dxil.sh "$out" & newer=$!
scripts/compile-dxbc.sh "$out/dxbc" & older=$!
wait "$newer"; status=$?
wait "$older" && [ "$status" = 0 ] || exit "$((status ? status : 1))"
for file in tests/shaders/compiled/*.dxil tests/shaders/compiled/dxbc/*.dxbc; do
  cmp "$file" "$out/${file#tests/shaders/compiled/}" || { echo "run scripts/compile-dxil.sh and compile-dxbc.sh, and commit the result"; exit 1; }
done
echo "PASS the compiled shaders match their source"
