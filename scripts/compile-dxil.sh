#!/bin/bash
# Compiles tests/shaders/triangle.hlsl to DXIL with Microsoft's DXC, which runs in Wine.
# Usage: scripts/compile-dxil.sh [output folder inside the project]    (default tests/shaders/compiled)
#
# The results are committed, so building the engine needs neither Wine nor DXC. Run this after changing the shader.
# docs/ENVIRONMENT.md says where to get DXC.
set -euo pipefail
cd "$(dirname "$0")/.."
out="${1:-tests/shaders/compiled}"
dxc=build/tools/dxc/bin/x64/dxc.exe
cli=app/.build/debug/ironveil-cli
[ -f "$dxc" ] || { echo "DXC is missing, see docs/ENVIRONMENT.md" >&2; exit 2; }
[ -x "$cli" ] || { echo "run this first: swift build --package-path app --product ironveil-cli" >&2; exit 2; }
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
mkdir -p "$out"

compile() { # <stage> <target>
  # A home for each stage, so that both can run at the same time.
  export IRONVEIL_HOME="$PWD/build/dxc-home-$1"
  mkdir -p "$IRONVEIL_HOME"
  ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
  ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"
  # -Qstrip_debug and -Qstrip_reflect keep the file small and free of paths, like the shaders games ship.
  "$cli" run --share "$PWD" "$dxc" -nologo -WX -T "$2" -E "$1_main" -Qstrip_debug -Qstrip_reflect \
    -Fo "G:\\${out//\//\\}\\triangle.$1.dxil" 'G:\tests\shaders\triangle.hlsl'
}
compile vertex vs_6_0 & vertex=$!
compile pixel ps_6_0 & pixel=$!
failed=0
wait "$vertex" || failed=1
wait "$pixel" || failed=1
exit "$failed"
