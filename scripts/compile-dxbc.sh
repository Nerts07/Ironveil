#!/bin/bash
# Compiles tests/shaders/*.hlsl to DXBC, the older format of compiled shaders, with the compiler of Wine.
# Usage: scripts/compile-dxbc.sh [output folder inside the project]    (default tests/shaders/compiled/dxbc)
#
# The results are committed, like those of compile-dxil.sh. Some shaders have none: they need shader model 6, or something that
# Wine's compiler does not know. The tests then take the newer format.
set -euo pipefail
cd "$(dirname "$0")/.."
out="${1:-tests/shaders/compiled/dxbc}"
[ -x app/.build/debug/ironveil-cli ] || { echo "run this first: swift build --package-path app --product ironveil-cli" >&2; exit 2; }
command -v x86_64-w64-mingw32-g++ >/dev/null || { echo "mingw-w64 is missing" >&2; exit 2; }
runner=build/tools/run_all.exe compiler=build/tools/compile_shader.exe parts=build/dxbc-parts-$$
trap 'rm -rf "$parts"' EXIT
mkdir -p "$out" "$parts" build/tools
[ "$runner" -nt tests/windows/run_all.cpp ] || x86_64-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -static tests/windows/run_all.cpp -o "$runner"
[ "$compiler" -nt tests/windows/compile_shader.cpp ] ||
  x86_64-w64-mingw32-g++ -O2 -Wall -Wextra -static -mwindows tests/windows/compile_shader.cpp -o "$compiler" -ld3dcompiler_47

compile() { # <source> <entry> <kind> <output name>
  local line="G:/$compiler G:/$1 $2 $3_5_1 G:/$out/$4.dxbc"
  echo "${line//\//\\}" >>"$parts/list.txt"
}
for file in triangle cube; do
  compile tests/shaders/$file.hlsl vertex_main vs $file.vertex
  compile tests/shaders/$file.hlsl pixel_main ps $file.pixel
done
# The compiler stops at the first thing in a file that it does not know, so each shader gets a file with only what it uses.
for name in $(python3 -I tests/shaders/slice.py tests/shaders/compute.hlsl "$parts"); do
  compile "$parts/compute.$name.hlsl" "$name" "${name##*_}" "compute.$name"
done
scripts/run-in-wine.sh "$runner" "G:\\build\\${parts##*/}\\list.txt" >"$parts/log.txt" 2>&1 || true  # see above
grep -aoE 'FAIL compile [a-z_]+' "$parts/log.txt" | sed 's/FAIL compile/not as DXBC:/'
echo "$(find "$out" -name '*.dxbc' | wc -l | tr -d ' ') shaders in $out"
