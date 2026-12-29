#!/bin/bash
# Builds build/Ironveil.app. It is signed for this Mac only, not for sharing.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
swift build --package-path app -c release --product Ironveil
binary="$(swift build --package-path app -c release --show-bin-path)/Ironveil"

app=build/Ironveil.app
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$binary" "$app/Contents/MacOS/Ironveil"
cp app/Info.plist "$app/Contents/Info.plist"
cp app/Icon.icns "$app/Contents/Resources/Icon.icns"
cp runtime/manifest.json runtime/mac32.json runtime/steam.json "$app/Contents/Resources/"
scripts/build-steam-helper.sh "$app/Contents/Resources/steam_webhelper.exe"
scripts/build-app-name.sh "$app/Contents/Resources/app_name.dylib"
scripts/build-less-lag.sh "$app/Contents/Resources/less_lag.dylib"
codesign --force --sign - "$app"
echo "built $app"
