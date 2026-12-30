#!/bin/bash
# Builds the part that shows old OpenGL games evenly. Usage: scripts/build-gl-pace.sh <file.dylib>
set -euo pipefail
cd "$(dirname "$0")/.."
# For both processors, because the older Wine runs in Rosetta.
xcrun clang++ -std=c++20 -Os -Wall -Wextra -fobjc-arc -fno-exceptions -fvisibility=hidden -arch x86_64 -arch arm64 -mmacosx-version-min=15.0 -Icommon \
  -dynamiclib -install_name gl_pace.dylib tools/gl_pace.mm -framework AppKit -framework CoreVideo -framework OpenGL -o "$1"
codesign --force --sign - "$1" 2>/dev/null
