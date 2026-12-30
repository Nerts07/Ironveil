#!/bin/bash
# Draws the icon with tools/icon.cpp and makes app/Icon.icns, about 15 seconds. Only needed after a change of the drawing.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
work="$(mktemp -d)"
trap 'rm -r "$work"' EXIT
xcrun clang++ -std=c++20 -O3 -ffast-math -Wall -Wextra tools/icon.cpp -o "$work/icon"
"$work/icon" 1024 "$work/icon.pam"
xcrun swift tools/pam_to_png.swift "$work/icon.pam" "$work/1024.png"
mkdir "$work/Icon.iconset"
for size in 16 32 128 256 512; do
  sips -z $size $size "$work/1024.png" --out "$work/Icon.iconset/icon_${size}x$size.png" >/dev/null
  sips -z $((2 * size)) $((2 * size)) "$work/1024.png" --out "$work/Icon.iconset/icon_${size}x$size@2x.png" >/dev/null
done
iconutil -c icns "$work/Icon.iconset" -o app/Icon.icns
