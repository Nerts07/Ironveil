#!/bin/bash
# Builds the Windows test programs with mingw-w64 into build/windows-tests.
set -euo pipefail
cd "$(dirname "$0")/.."
out=build/windows-tests
mkdir -p "$out"
flags=(-std=c++20 -O2 -Wall -Wextra -static -mwindows -Wl,--subsystem,windows)
x86_64-w64-mingw32-g++ "${flags[@]}" tests/windows/d3d11_triangle.cpp -o "$out/d3d11_triangle.exe" \
  -ld3d11 -ldxgi -ld3dcompiler_47 -ldxguid -luuid & first=$!
x86_64-w64-mingw32-g++ "${flags[@]}" tests/windows/d3d12_triangle.cpp -o "$out/d3d12_triangle.exe" \
  -ld3d12 -ldxgi -ld3dcompiler_47 -ldxguid -luuid & second=$!
failed=0
wait "$first" || failed=1
wait "$second" || failed=1
exit "$failed"
