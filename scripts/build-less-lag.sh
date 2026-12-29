#!/bin/bash
# Builds our small library that makes games react faster. Usage: scripts/build-less-lag.sh <file.dylib>
set -euo pipefail
cd "$(dirname "$0")/.."
# For both processors: Wine runs in Rosetta today, and as an ARM program later.
# Nothing of Metal or AppKit is linked. Every program of Wine loads this library, and most of them have no graphics.
xcrun clang++ -std=c++20 -Os -Wall -Wextra -fobjc-arc -fno-exceptions -fvisibility=hidden -arch x86_64 -arch arm64 -mmacosx-version-min=15.0 \
  -dynamiclib -install_name less_lag.dylib -Icommon tools/less_lag.mm common/pacer.cpp -framework CoreFoundation -o "$1"
codesign --force --sign - "$1" 2>/dev/null
