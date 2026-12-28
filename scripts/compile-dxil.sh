#!/bin/bash
# Compiles tests/shaders/*.hlsl to DXIL with Microsoft's DXC, which runs in Wine.
# Usage: scripts/compile-dxil.sh [output folder inside the project]    (default tests/shaders/compiled)
#
# The results are committed, so building the engine needs neither Wine nor DXC. Run this after changing a shader.
# docs/ENVIRONMENT.md says where to get DXC.
set -euo pipefail
cd "$(dirname "$0")/.."
out="${1:-tests/shaders/compiled}"
dxc=build/tools/dxc/bin/x64/dxc.exe
cli=app/.build/debug/ironveil-cli
runner=build/tools/run_all.exe
[ -f "$dxc" ] || { echo "DXC is missing, see docs/ENVIRONMENT.md" >&2; exit 2; }
[ -x "$cli" ] || { echo "run this first: swift build --package-path app --product ironveil-cli" >&2; exit 2; }
command -v x86_64-w64-mingw32-g++ >/dev/null || { echo "mingw-w64 is missing" >&2; exit 2; }
[ "$runner" -nt tests/windows/run_all.cpp ] ||
  x86_64-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -static tests/windows/run_all.cpp -o "$runner"

export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
export IRONVEIL_HOME="$PWD/build/dxc-home"
mkdir -p "$out" "$IRONVEIL_HOME"
ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"

# All programs run inside one Wine, which is much faster than starting it for each. The program sees the project as G:.
list=build/dxc-commands-$$.txt
trap 'rm -f "$list"' EXIT
windows() { echo "G:\\${1//\//\\}"; }
dxc() { # <source name> <output name> <arguments>
  local source="$1" result="$2"
  shift 2
  echo "$(windows "$dxc") -nologo $* -Fo $(windows "$out/$result.dxil") $(windows "tests/shaders/$source.hlsl")" >>"$list"
}
# -Qstrip_debug and -Qstrip_reflect keep the files small and free of paths, like the shaders games ship.
strip="-WX -Qstrip_debug -Qstrip_reflect"
for name in triangle cube; do
  dxc $name $name.vertex -T vs_6_0 -E vertex_main $strip
  dxc $name $name.pixel -T ps_6_0 -E pixel_main $strip
done
# Root signatures as Microsoft's compiler writes them, to compare ours with.
for version in 1_0 1_1; do dxc cube cube.root_$version -T rootsig_$version -E ROOT_SIGNATURE; done
# In compute.hlsl, the end of a name says what kind of shader it is.
for name in $(sed -nE 's/^[A-Za-z0-9]+ ([a-z_]+_(cs|vs|ps|gs))\(.*/\1/p' tests/shaders/compute.hlsl); do
  dxc compute compute.$name -T "${name##*_}_6_0" -E "$name" $strip
done
"$cli" run --share "$PWD" "$runner" "$(windows "$list")"
