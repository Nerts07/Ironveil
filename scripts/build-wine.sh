#!/bin/bash
# Builds the engine for Wine into build/wine: ironveil.dll, d3d12.dll, dxgi.dll, ironveil.so and Apple's converter.
# A program uses them when they lie beside its .exe and WINEDLLOVERRIDES has "d3d12,dxgi=n".
set -euo pipefail
cd "$(dirname "$0")/.."
[ -f build/CMakeCache.txt ] || cmake -B build >/dev/null
[ -f build/windows/CMakeCache.txt ] || cmake -B build/windows -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/mingw-w64.cmake" >/dev/null
cmake --build build --target ironveil_unix -j4 >/dev/null & mac=$!
cmake --build build/windows -j4 >/dev/null & windows=$!
wait "$mac"
wait "$windows"
converter=$(sed -n 's/^IRONVEIL_SHADER_CONVERTER_DIR:PATH=//p' build/CMakeCache.txt)
mkdir -p build/wine
cp build/windows/frontend/{ironveil,d3d12,dxgi}.dll build/bridge/ironveil.so build/wine/
cp -c "$converter/lib/libmetalirconverter.dylib" build/wine/  # a clone, which takes no space
echo "built build/wine"
