#!/bin/bash
# Checks that input reaches the screen quickly, with our library against input lag. About 45 seconds.
# Without the library, these games show input after more than 100 ms. scripts/measure-lag.sh has more kinds of games.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
mkdir -p build/lag
swift build --package-path app --product ironveil-cli >build/lag/build.log 2>&1 || { cat build/lag/build.log; exit 1; }
export LAG_LIBRARY="$PWD/build/lag/less_lag.dylib"
scripts/build-less-lag.sh "$LAG_LIBRARY"
LAG_LIMIT=45 scripts/measure-lag.sh dx12 dx11 dx12-unreal dx11-unity dx12-waitable && echo "PASS input lag"
