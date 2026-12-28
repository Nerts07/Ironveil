#!/bin/bash
# Builds our small Windows program that makes the windows of Steam visible. Usage: scripts/build-steam-helper.sh <file.exe>
set -euo pipefail
cd "$(dirname "$0")/.."
# A reproducible file: the app compares it with the one in Steam's folder. Mingw's linker puts the time in otherwise.
x86_64-w64-mingw32-g++ -Os -s -std=c++20 -Wall -Wextra -static -municode -mwindows -Wl,--no-insert-timestamp \
  tools/steam_webhelper.cpp -o "$1"
