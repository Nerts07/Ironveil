#!/bin/bash
# Builds the Windows test programs with mingw-w64 into build/windows-tests.
set -euo pipefail
cd "$(dirname "$0")/.."
out=build/windows-tests
mkdir -p "$out"

build() { # <processor> <source> <output> <product name> <library>
  "$1-w64-mingw32-windres" -I tests/windows "-DPRODUCT=\\\"$4\\\"" tests/windows/test.rc -O coff -o "$out/$3.res"
  "$1-w64-mingw32-g++" -std=c++20 -O2 -Wall -Wextra -static -mwindows "tests/windows/$2.cpp" "$out/$3.res" \
    -o "$out/$3.exe" "-l$5" -ldxgi -ld3dcompiler_47 -ldxguid -luuid
  rm "$out/$3.res"
}

old() { # <processor> <source> <output> <libraries>...
  local processor="$1" source="$2" output="$3"
  shift 3
  "$processor-w64-mingw32-g++" -std=c++20 -O2 -Wall -Wextra -static -mwindows "tests/windows/$source.cpp" \
    -o "$out/$output.exe" "$@" -lgdi32 -luuid
}

jobs=()
# The graphics of old games, for both processors.
for pair in x86_64: i686:_32; do
  old "${pair%:*}" d3d9_triangle "d3d9_triangle${pair#*:}" -ld3d9 -ld3dcompiler_47 & jobs+=($!)
  old "${pair%:*}" opengl_triangle "opengl_triangle${pair#*:}" -lopengl32 & jobs+=($!)
  old "${pair%:*}" free_code "free_code${pair#*:}" & jobs+=($!)
  old "${pair%:*}" speed "speed${pair#*:}" -msse2 -mfpmath=sse -mconsole & jobs+=($!)
  old "${pair%:*}" font_list "font_list${pair#*:}" -ldwrite & jobs+=($!)
done
old i686 d3d8_triangle d3d8_triangle_32 -ld3d8 & jobs+=($!)  # Direct3D 8 never existed for 64-bit programs
old i686 opengl_calls opengl_calls_32 -lopengl32 & jobs+=($!)
old x86_64 start_program start_program -municode -mconsole & jobs+=($!)
old x86_64 game_keys game_keys -mconsole & jobs+=($!)
old x86_64 window_lock window_lock & jobs+=($!)  # shows a fault of Wine, so no script expects it to pass
build x86_64 d3d11_triangle d3d11_triangle "DX11 Triangle" d3d11 & jobs+=($!)
build x86_64 d3d12_triangle d3d12_triangle "DX12 Triangle" d3d12 & jobs+=($!)
build i686 d3d11_triangle d3d11_triangle_32 "DX11 Triangle 32-bit" d3d11 & jobs+=($!)
x86_64-w64-mingw32-g++ -O2 -Wall -Wextra -static -mwindows tests/windows/sample_setup.cpp \
  -o "$out/sample_setup.exe" & jobs+=($!)
x86_64-w64-mingw32-g++ -O2 -Wall -Wextra -static -mwindows tests/windows/play_keys.cpp \
  -o "$out/play_keys.exe" & jobs+=($!)
# The same sources as the native programs of engine milestones 3 and 5.
x86_64-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -static -mwindows tests/cube/d3d12_cube.cpp tests/triangle/platform_windows.cpp \
  -o "$out/cube.exe" -ld3d12 -ldxgi -ldxguid -luuid & jobs+=($!)
x86_64-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -static -mwindows tests/triangle/d3d12_triangle.cpp tests/triangle/platform_windows.cpp \
  -o "$out/triangle.exe" -ld3d12 -ldxgi -ldxguid -luuid & jobs+=($!)
for name in d3d12_test d3d12_scene_test d3d12_compute_test d3d12_draw_test d3d12_basics_test d3d12_memory_test; do
  x86_64-w64-mingw32-g++ -std=c++20 -O1 -Wall -Wextra -static -mwindows '-DTRIANGLE_DXIL_FOLDER="G:/tests/shaders/compiled"' tests/native/$name.cpp \
    tests/triangle/platform_windows.cpp -o "$out/$name.exe" -ld3d12 -ldxgi -ldxguid -luuid & jobs+=($!)
done
x86_64-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -static -mwindows tests/windows/d3d11on12_test.cpp \
  -o "$out/d3d11on12_test.exe" -ld3d11 -ld3d12 -ldxgi -ldxguid -luuid & jobs+=($!)
x86_64-w64-mingw32-g++ -O2 -Wall -Wextra -static -mwindows tests/windows/compile_shader.cpp \
  -o "$out/compile_shader.exe" -ld3dcompiler_47 & jobs+=($!)
failed=0
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
exit "$failed"
