#!/bin/bash
# Starts old and 32-bit Windows programs many times, because a fault in Rosetta made them crash at random. With our library
# against it, tools/keep_mode.cpp, at most one start in 40 may fail. About three minutes for all.
# Usage: scripts/test-32bit.sh [starts] [name of a test]...    (default 40 starts of all but the two with Vulkan)
# KEEP_MODE=0 leaves the library out, to see the fault. DirectX 8 and 9 with Vulkan do not work with 32 bits, see docs/DECISIONS.md, 46.
set -euo pipefail
cd "$(dirname "$0")/.."
starts="${1:-40}"
[ $# = 0 ] || shift
real="$HOME/Library/Application Support/Ironveil"
id="$(plutil -extract id raw -o - runtime/manifest.json)"
work="$PWD/build/32bit-test"
programs="$PWD/build/windows-tests"
scripts/build-windows-tests.sh
mkdir -p "$work"
if [ "${KEEP_MODE:-1}" = 1 ]; then
  scripts/build-keep-mode.sh "$work/keep_mode.dylib"
  scripts/build-bundle-gl.sh "$work/bundle_gl.dylib"  # DirectX 8 and 9 draw with OpenGL, too
  export KEEP_MODE_LIBRARY="$work/keep_mode.dylib:$work/bundle_gl.dylib"
fi

all=(
  dx9-opengl-32=d3d9_triangle_32.exe,WINE_D3D_CONFIG=renderer=gl
  dx9-vulkan-32=d3d9_triangle_32.exe,WINE_D3D_CONFIG=renderer=vulkan
  dx8-opengl-32=d3d8_triangle_32.exe,WINE_D3D_CONFIG=renderer=gl
  dx8-vulkan-32=d3d8_triangle_32.exe,WINE_D3D_CONFIG=renderer=vulkan
  opengl-32=opengl_triangle_32.exe
  dx11-32=d3d11_triangle_32.exe
  dx9-opengl-64=d3d9_triangle.exe,WINE_D3D_CONFIG=renderer=gl
  dx9-vulkan-64=d3d9_triangle.exe,WINE_D3D_CONFIG=renderer=vulkan
  opengl-64=opengl_triangle.exe
  dx11-64=d3d11_triangle.exe
  frees-code-32=free_code_32.exe
  frees-code-64=free_code.exe
)
jobs=()
for job in "${all[@]}"; do
  name="${job%%=*}"
  if [ $# = 0 ] && [[ "$name" != dx?-vulkan-32 ]] || [[ " $* " == *" $name "* ]]; then jobs+=("$job"); fi
done
for job in "${jobs[@]}"; do
  folder="$work/${job%%=*}"
  rm -rf "$folder"
  mkdir -p "$folder"
  # The same clone of the template that the app gives a new game.
  cp -Rc "$real/templates/$id" "$folder/prefix"
  ln -sfn "$programs" "$folder/prefix/dosdevices/g:"
done
/usr/bin/python3 -I tests/wine/many_starts.py "$real/runtimes/$id/wine" "$work" "$programs" "$starts" 4 "${jobs[@]}"
