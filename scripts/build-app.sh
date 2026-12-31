#!/bin/bash
# Builds build/Ironveil.app. It is signed for this Mac only, not for sharing.
# While Ironveil runs, the new one stays in build/next, because its games still use the old one. Run this again later.
# "scripts/build-app.sh next" always leaves it there, for scripts/release.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
swift build --package-path app -c release --product Ironveil
binary="$(swift build --package-path app -c release --show-bin-path)/Ironveil"

app=build/next/Ironveil.app
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$binary" "$app/Contents/MacOS/Ironveil"
cp app/Info.plist "$app/Contents/Info.plist"
# macOS keeps the icon of an app until its version changes, also for the files that it opens.
plutil -replace CFBundleVersion -string "$(date +%Y%m%d.%H%M%S)" "$app/Contents/Info.plist"
cp app/Icon.icns "$app/Contents/Resources/Helmet.icns"  # a new icon needs a new name here and in Info.plist
cp app/Exe.icns app/Scenes.metal app/Cinema.metal app/Controller.png app/Stick.png "$app/Contents/Resources/"
cp runtime/manifest.json runtime/manifest-arm64.json runtime/mac32.json runtime/steam.json runtime/epic.json "$app/Contents/Resources/"
scripts/build-steam-helper.sh "$app/Contents/Resources/steam_webhelper.exe"
scripts/build-controllers.sh "$app/Contents/Resources/controllers"
scripts/build-app-name.sh "$app/Contents/Resources/app_name.dylib"
scripts/build-less-lag.sh "$app/Contents/Resources/less_lag.dylib"
scripts/build-keep-mode.sh "$app/Contents/Resources/keep_mode.dylib"
scripts/build-bundle-gl.sh "$app/Contents/Resources/bundle_gl.dylib"
scripts/build-gl-display.sh "$app/Contents/Resources/gl_display.dylib"
scripts/build-game-keys.sh "$app/Contents/Resources/game_keys.dylib"
scripts/build-gl-pace.sh "$app/Contents/Resources/gl_pace.dylib"
scripts/build-driver.sh "$app/Contents/Resources/driver"  # for Wine for ARM64
# Without this, the program would tell everybody the folders and the user name of the Mac that built it.
strip -S -x "$app/Contents/MacOS/Ironveil"
if grep -rqaF "$HOME/" "$app"; then echo "the app still contains paths of this Mac" >&2; exit 1; fi
codesign --force --sign - "$app"
if [ "${1:-}" = next ]; then
  echo "built $app"
elif pgrep -qf "$PWD/build/Ironveil.app/Contents/MacOS/Ironveil"; then
  echo "built $app. Ironveil is running, so build/Ironveil.app is still the old one"
else
  rm -rf build/Ironveil.app
  mv "$app" build/Ironveil.app
  echo "built build/Ironveil.app"
fi
