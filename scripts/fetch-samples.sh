#!/bin/bash
# Downloads the Microsoft samples that engine milestone 7 runs, and two headers they need, into build/samples.
# About 50 MB. All of it has the MIT licence. Git ignores the folder, and nothing of it belongs in our repository.
# The versions are fixed, and Git checks every file against its checksum.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/samples

fetch() { # <folder> <address> <commit> <patterns of files>
  local folder="build/samples/$1" address="$2" commit="$3"
  shift 3
  if [ "$(git -C "$folder" rev-parse HEAD 2>/dev/null)" = "$commit" ] && [ -e "$folder/.git/complete" ]; then return; fi
  rm -rf "$folder"
  git init -q "$folder"
  git -C "$folder" remote add origin "$address"
  git -C "$folder" config extensions.partialClone origin  # fetch only the files that are checked out
  git -C "$folder" sparse-checkout set --no-cone "$@"
  git -C "$folder" fetch -q --depth 1 --filter=blob:none origin "$commit"
  git -C "$folder" -c advice.detachedHead=false checkout -q FETCH_HEAD
  touch "$folder/.git/complete"
}

hello=/Samples/Desktop/D3D12HelloWorld/src
patterns=(/LICENSE /Libraries/D3DX12Residency/)
for name in Window Triangle Texture Bundles ConstBuffers FrameBuffering; do patterns+=("$hello/Hello$name/"); done
for name in AsyncCommands Bundles DepthBoundsTest DynamicIndexing ExecuteIndirect Fullscreen HDR Multithreading nBodyGravity \
  PipelineStateCache PredicationQueries ReservedResources Residency SM6WaveIntrinsics SmallResources; do patterns+=("/Samples/Desktop/D3D12$name/"); done
fetch DirectX-Graphics-Samples https://github.com/microsoft/DirectX-Graphics-Samples 6cbc15a09be3cfda26a02791e9f9321ba5e62b4e "${patterns[@]}" '!*.png' '!*.gif'
fetch DirectX-Headers https://github.com/microsoft/DirectX-Headers 4f308ef5a88aa602c512e5a1bf47801db851d79c /LICENSE '/include/directx/d3dx12*.h'
fetch DirectXMath https://github.com/microsoft/DirectXMath 93e6399d6d15e1e57f80b5cea04d5a8eb892d693 /LICENSE /Inc/
