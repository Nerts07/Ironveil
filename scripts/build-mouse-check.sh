#!/bin/bash
# Builds "build/Mouse Check.app", which counts whether a mouse is as fast upwards as sideways. See tests/tools/mouse_check.mm.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
app="build/Mouse Check.app"
mkdir -p "$app/Contents/MacOS"
xcrun clang++ -std=c++20 -Os -Wall -Wextra -fobjc-arc -mmacosx-version-min=15.0 tests/tools/mouse_check.mm -framework AppKit -framework GameController \
  -o "$app/Contents/MacOS/mouse_check"
cat >"$app/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>app.ironveil.mousecheck</string>
<key>CFBundleExecutable</key><string>mouse_check</string>
<key>CFBundleName</key><string>Mouse Check</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>NSHighResolutionCapable</key><true/>
</dict></plist>
PLIST
codesign --force --sign - "$app" 2>/dev/null
echo "built $app"
