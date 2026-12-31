#!/bin/bash
# Builds the part that lets macOS's shortcuts rest in Windows games. Usage: scripts/build-game-keys.sh <file.dylib>
set -euo pipefail
cd "$(dirname "$0")/.."
# For both processors, because the older Wine runs in Rosetta.
xcrun clang++ -std=c++20 -Os -Wall -Wextra -fobjc-arc -fno-exceptions -fvisibility=hidden -arch x86_64 -arch arm64 -mmacosx-version-min=15.0 \
  -dynamiclib -install_name game_keys.dylib -Icommon tools/game_keys.mm -framework AppKit -o "$1"
codesign --force --sign - "$1" 2>/dev/null
