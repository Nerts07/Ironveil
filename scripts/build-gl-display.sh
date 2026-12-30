#!/bin/bash
# Builds the performance display for old OpenGL games. Usage: scripts/build-gl-display.sh <file.dylib>
set -euo pipefail
cd "$(dirname "$0")/.."
# For both processors, because the older Wine runs in Rosetta.
xcrun clang++ -std=c++20 -Os -Wall -Wextra -fobjc-arc -fno-exceptions -fvisibility=hidden -arch x86_64 -arch arm64 -mmacosx-version-min=15.0 \
  -dynamiclib -install_name gl_display.dylib tools/gl_display.mm -framework Foundation -framework CoreGraphics -framework CoreText -framework OpenGL -o "$1"
codesign --force --sign - "$1" 2>/dev/null
