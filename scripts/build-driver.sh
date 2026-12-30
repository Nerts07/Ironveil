#!/bin/bash
# Builds our driver for Wine for ARM64, tools/driver, into a folder for WINEDLLPATH. See docs/DECISIONS.md, 65.
# The ARM part needs a linker for Windows files. Apple has none, so it takes the one of an installed Rust (rust-lld).
# Usage: scripts/build-driver.sh <folder>
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
out="$1" name=wineironveil
linker="$(ls "$HOME"/.rustup/toolchains/*/lib/rustlib/*/bin/rust-lld 2>/dev/null | head -1)"
[ -n "$linker" ] || { echo "rust-lld is missing. It comes with Rust, see docs/ENVIRONMENT.md" >&2; exit 2; }
export DYLD_LIBRARY_PATH="${linker%/lib/rustlib/*}/lib"  # where Rust keeps the libraries of its linker
rm -rf "$out"
mkdir -p "$out"/{aarch64-windows,i386-windows,aarch64-unix,obj}

# One file for ARM and for 64-bit x86 programs, because both look for it in the same place. See tools/driver/hybrid.S.
for library in kernel32:LoadLibraryW ntdll:NtQueryVirtualMemory; do
  definition="$out/obj/${library%%:*}.def"
  printf 'LIBRARY %s.dll\nEXPORTS\n%s\n' "${library%%:*}" "${library#*:}" >"$definition"
  "$linker" -flavor link /lib /machine:arm64x "/def:$definition" "/defArm64Native:$definition" "/out:$out/obj/${library%%:*}.lib"
done
for processor in aarch64 x86_64; do
  for source in driver.c hybrid.S; do
    xcrun clang -target $processor-pc-windows-msvc -Os -Wall -Wextra -ffreestanding -fno-stack-protector -c "tools/driver/$source" \
      -o "$out/obj/$source-$processor.o"
  done
done
"$linker" -flavor link /dll /nodefaultlib /entry:DllMain /machine:arm64x "$out"/obj/*.o "$out"/obj/*.lib \
  "/out:$out/aarch64-windows/$name.drv" /noimplib
i686-w64-mingw32-gcc -Os -Wall -Wextra -O2 -ffreestanding -msse2 -mfpmath=sse -shared -nostdlib -Wl,-e,_DllMain@12,--enable-stdcall-fixup,--no-insert-timestamp \
  tools/driver/driver.c tools/driver/bundle_gl.c -o "$out/i386-windows/$name.drv" -lkernel32 -lntdll
# Wine takes only files from there that say they belong to it, at the place of the old DOS program.
for file in "$out"/{aarch64-windows,i386-windows}/$name.drv; do
  printf 'Wine builtin DLL\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0' | dd of="$file" bs=1 seek=64 conv=notrunc 2>/dev/null
done
mac=(-Os -Wall -Wextra -arch arm64 -mmacosx-version-min=27.0)
xcrun clang "${mac[@]}" -c tools/steam_dock.c -o "$out/obj/steam_dock.o"
xcrun clang++ "${mac[@]}" -std=c++20 -fno-exceptions -fobjc-arc -fvisibility=hidden -Icommon -c tools/less_lag.mm -o "$out/obj/less_lag.o"
xcrun clang++ "${mac[@]}" -std=c++20 -fno-exceptions -fvisibility=hidden -Icommon -dynamiclib -install_name $name.so tools/driver/*.cpp common/pacer.cpp \
  "$out/obj/steam_dock.o" "$out/obj/less_lag.o" \
  -framework CoreFoundation -lobjc -o "$out/aarch64-unix/$name.so"
codesign --force --sign - "$out/aarch64-unix/$name.so" 2>/dev/null
rm -r "$out/obj"
