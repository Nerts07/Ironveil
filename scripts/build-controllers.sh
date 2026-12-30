#!/bin/bash
# Builds the helper that lists controllers. Usage: scripts/build-controllers.sh <file>
set -euo pipefail
cd "$(dirname "$0")/.."
# For both processors, because it opens the library of either Wine.
xcrun clang -Os -Wall -Wextra -arch x86_64 -arch arm64 -mmacosx-version-min=15.0 tools/controllers.c -o "$1"
codesign --force --sign - "$1" 2>/dev/null
