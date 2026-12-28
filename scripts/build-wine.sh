#!/bin/bash
# Builds the engine for Wine into build/wine: ironveil.dll, d3d11.dll, d3d12.dll, dxgi.dll, ironveil.so and the two shader converters.
# A program uses them when they lie beside its .exe and WINEDLLOVERRIDES has "d3d11,dxgi=n,b;d3d12=n".
# d3d11.dll passes normal Direct3D 11 on to Mullion, so Wine may also use its own files for that.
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
cp build/windows/frontend/{ironveil,d3d11,d3d12,dxgi}.dll build/bridge/ironveil.so build/wine/
cp -c "$converter/lib/libmetalirconverter.dylib" build/wine/  # a clone, which takes no space
dxilconv=$(sed -n 's/^IRONVEIL_DXILCONV_LIBRARY:FILEPATH=//p' build/CMakeCache.txt)
if otool -L build/bridge/ironveil.so | grep -q libdxilconv; then cp -c "$dxilconv" build/wine/; else rm -f build/wine/libdxilconv.dylib; fi
echo "built build/wine"
