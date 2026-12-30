#!/bin/bash
# Makes app/Exe.icns, the picture of .exe files in Finder, from app/Icon.icns. Only needed after a change of the icon.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
work="$(mktemp -d)"
trap 'rm -r "$work"' EXIT
sips -s format png app/Icon.icns --out "$work/icon.png" >/dev/null
xcrun swift tools/exe_icon.swift "$work/icon.png" "$work/page.png"
mkdir "$work/Exe.iconset"
for size in 16 32 128 256 512; do
  sips -z $size $size "$work/page.png" --out "$work/Exe.iconset/icon_${size}x$size.png" >/dev/null
  sips -z $((2 * size)) $((2 * size)) "$work/page.png" --out "$work/Exe.iconset/icon_${size}x$size@2x.png" >/dev/null
done
iconutil -c icns "$work/Exe.iconset" -o app/Exe.icns
