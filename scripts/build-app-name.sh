#!/bin/bash
# Builds our small library that shows a game's own name instead of "Wine", and one icon for Steam. Usage: scripts/build-app-name.sh <file.dylib>
set -euo pipefail
cd "$(dirname "$0")/.."
# For both processors: Wine runs in Rosetta today, and as an ARM program later.
xcrun clang -Os -Wall -Wextra -arch x86_64 -arch arm64 -mmacosx-version-min=15.0 -dynamiclib -install_name app_name.dylib \
  tools/app_name.c tools/steam_dock.c -framework CoreFoundation -lobjc -o "$1"
codesign --force --sign - "$1" 2>/dev/null
