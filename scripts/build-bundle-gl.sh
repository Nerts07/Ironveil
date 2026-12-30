#!/bin/bash
# Builds our small library that lets old OpenGL games cross over to macOS once for many calls. Usage: scripts/build-bundle-gl.sh <file.dylib>
set -euo pipefail
cd "$(dirname "$0")/.."
# For both processors, because Wine may run as an ARM program later. There it does nothing.
xcrun clang++ -std=c++20 -Os -Wall -Wextra -fno-exceptions -fvisibility=hidden -arch x86_64 -arch arm64 -mmacosx-version-min=15.0 \
  -dynamiclib -install_name bundle_gl.dylib tools/bundle_gl.cpp -o "$1"
codesign --force --sign - "$1" 2>/dev/null
