#!/bin/bash
# Draws the controller of the controller page with tools/controller.cpp: app/Controller.png and app/Stick.png. Only needed after a
# change of the drawing.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
work="$(mktemp -d)"
trap 'rm -r "$work"' EXIT
xcrun clang++ -std=c++20 -O3 -ffast-math -Wall -Wextra tools/controller.cpp -o "$work/controller"
"$work/controller" pad 1500 "$work/Controller.pam"
"$work/controller" stick 220 "$work/Stick.pam"
for name in Controller Stick; do xcrun swift tools/pam_to_png.swift "$work/$name.pam" "app/$name.png"; done
