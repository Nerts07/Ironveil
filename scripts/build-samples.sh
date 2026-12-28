#!/bin/bash
# Builds Microsoft's Direct3D 12 samples for Windows into build/samples/bin. Usage: scripts/build-samples.sh [sample]...
# Needs scripts/fetch-samples.sh first. tests/samples has what is ours: a header for GCC, and capture.cpp, which saves
# pictures. The samples are not changed.
set -euo pipefail
cd "$(dirname "$0")/.."
source=build/samples/DirectX-Graphics-Samples
bin=build/samples/bin
headers=build/samples/include
[ -d "$source" ] || { echo "run scripts/fetch-samples.sh first" >&2; exit 2; }
mkdir -p "$bin" "$headers" build/samples/obj

python3 -I tests/samples/prepare.py "$source/Samples/Desktop" third_party/DirectX-Headers/include "$headers" "$bin" build/samples/shaders.txt
if [ ! -e build/samples/shaders.done ] || ! cmp -s build/samples/shaders.txt build/samples/shaders.done; then
  scripts/run-in-wine.sh build/tools/run_all.exe 'G:\build\samples\shaders.txt'
  cp build/samples/shaders.txt build/samples/shaders.done
fi

flags=(-std=gnu++17 -O2 -w -fpermissive -DUNICODE -D_UNICODE -DNDEBUG -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000007
  -Itests/samples/include -I"$headers" -isystem third_party/DirectX-Headers/include -Ibuild/samples/DirectX-Headers/include/directx -Ibuild/samples/DirectXMath/Inc
  -I"$source/Libraries/D3DX12Residency")
libraries=(-ld3d12 -ldxgi -ldxguid -luuid -lole32 -lshell32 -luser32)

build() { # <project file>
  local project="$1" name folder object sources=() extra=()
  name=$(basename "$project" .vcxproj)
  folder=$(dirname "$project")
  for object in "$folder"/*.cpp; do
    [ "$(basename "$object")" = UILayer.cpp ] || sources+=("$object")
  done
  if [ -f "$folder/UILayer.cpp" ]; then  # see ui_layer.cpp
    sources+=(tests/samples/ui_layer.cpp)
    extra+=("-DSAMPLE=$name")
    if grep -q 'UpdateLabels(UINT' "$folder/UILayer.h"; then extra+=(-DSAMPLE_LABELS=UINT); else extra+=(-DSAMPLE_LABELS=); fi
  fi
  mkdir -p "$bin/$name"
  find "$folder" -maxdepth 1 -name '*.bin' -exec cp -c {} "$bin/$name/" \;
  x86_64-w64-mingw32-g++ "${flags[@]}" -include build/samples/obj/first.h ${extra[@]+"${extra[@]}"} -I"$folder" -I"$bin/$name" "${sources[@]}" build/samples/obj/capture.o -mwindows -static -o "$bin/$name/$name.exe" "${libraries[@]}"
}

# All samples begin with the same large headers, so read them only once.
cp tests/samples/include/first.h build/samples/obj/first.h
x86_64-w64-mingw32-g++ "${flags[@]}" -x c++-header tests/samples/include/first.h -o build/samples/obj/first.h.gch >build/samples/obj/first.log 2>&1 ||
  { cat build/samples/obj/first.log; exit 1; }
x86_64-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -DWIDL_EXPLICIT_AGGREGATE_RETURNS -c tests/samples/capture.cpp -o build/samples/obj/capture.o
jobs=()
names=()
for project in $(find "$source/Samples/Desktop" -name '*.vcxproj' | sort); do
  name=$(basename "$project" .vcxproj)
  [ "$name" = D3D12AsyncCommands ] && continue  # needs a newer Direct3D and Microsoft's ATL library
  if [ $# -gt 0 ] && [[ " $* " != *" $name "* ]]; then continue; fi
  build "$project" >"build/samples/obj/$name.log" 2>&1 & jobs+=($!)
  names+=("$name")
  while [ "$(jobs -rp | wc -l)" -ge 5 ]; do sleep 0.1; done
done
failed=0
for i in "${!jobs[@]}"; do
  if wait "${jobs[$i]}"; then echo "built ${names[$i]}"; else echo "FAILED ${names[$i]}, see build/samples/obj/${names[$i]}.log"; failed=1; fi
done
exit "$failed"
