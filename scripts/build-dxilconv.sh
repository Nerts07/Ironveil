#!/bin/bash
# Builds Microsoft's converter from DXBC (the shaders of Direct3D 11 and of older Direct3D 12 games) to DXIL, for macOS and
# apart from the engine. The first time takes two to three minutes. Result: build/dxilconv/own/dxbc2dxil and libdxilconv.dylib.
# Usage: build-dxilconv.sh [arm64|x86_64]    The second one goes to build/dxilconv/own-x86_64. Wine runs Intel programs.
#
# It needs the source in build/dxilconv/source, which this script does not download:
#   https://github.com/microsoft/DirectXShaderCompiler, commit b6a4228f970e6900a4caaf54e8ba95bf0d22f939 (v1.10.2611), without
#   its submodules
set -euo pipefail
cd "$(dirname "$0")/.."
work="$PWD/build/dxilconv" source="$PWD/build/dxilconv/source" arch="${1:-arm64}"
llvm="$work/llvm" own="$work/own" log="$work/build-$arch.log"
[ "$arch" = arm64 ] || llvm="$llvm-$arch" own="$own-$arch"
[ "$(git -C "$source" rev-parse HEAD 2>/dev/null)" = b6a4228f970e6900a4caaf54e8ba95bf0d22f939 ] || {
    echo "Missing: the source in build/dxilconv/source. See the top of this script." >&2
    exit 1
}

# The only change to Microsoft's files: do not force the SPIR-V part on, which needs two more projects.
git -C "$source" apply --check "$PWD/tests/dxilconv/no-spirv.patch" 2>/dev/null && git -C "$source" apply "$PWD/tests/dxilconv/no-spirv.patch"

# Direct3D's headers, with our stand-ins for the parts of Windows that they include.
mkdir -p "$work/headers/wsl/stubs" "$work/headers/directx"
cp -p third_party/DirectX-Headers/include/directx/{d3dcommon,dxgiformat}.h build/tools/dxc/inc/d3d12shader.h "$work/headers/directx/"
cp -p tests/dxilconv/windows/{rpc,rpcndr,oaidl,ocidl,unknwn}.h "$work/headers/wsl/stubs/"

libraries="Analysis AsmParser BitReader BitWriter Core DXIL DxcBindingTable DxcSupport DxilCompression DxilContainer DxilHash
    DxilPIXPasses DxilPdbInfo DxilRootSignature DxilValidation HLSL IRReader InstCombine Linker MSSupport PassPrinters ProfileData
    ScalarOpts Support Target TransformUtils Vectorize ipa ipo"
run() { "$@" >> "$log" 2>&1 || { grep -E 'error:|Error [0-9]|Undefined|", referenced' "$log" | sort | uniq -c | sort -rn | head -30; exit 1; }; }
: > "$log"
[ -f "$llvm/Makefile" ] || run cmake -S "$source" -B "$llvm" -C "$source/cmake/caches/PredefinedParams.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="$arch" -DHLSL_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_TESTS=OFF \
    -DENABLE_SPIRV_CODEGEN=OFF -DSPIRV_BUILD_TESTS=OFF -DLLVM_APPEND_VC_REV=OFF -DHLSL_SUPPORT_QUERY_GIT_COMMIT_INFO=OFF \
    -DDIRECTX_HEADER_INCLUDE_DIR="$work/headers"
# shellcheck disable=SC2086
run cmake --build "$llvm" -j6 --target $(printf 'LLVM%s ' $libraries)
run cmake -S tests/dxilconv -B "$own" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="$arch" -DDXC_SOURCE="$source" -DDXC_BUILD="$llvm" -DHEADERS="$work/headers"
run cmake --build "$own" -j6
echo "Built $own/dxbc2dxil"
