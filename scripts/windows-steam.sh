#!/bin/bash
# Runs Steam for Windows in Wine, in a prefix of its own. Milestone B6, a proof and not part of the app yet.
# Usage: scripts/windows-steam.sh [stop | options for Steam]...
#        -silent starts it without its large window, which saves memory
#        -applaunch 548430 -dx12 starts a game, here Deep Rock Galactic, with the options after the number
# Needs build/winsteam/prefix with Steam installed by Valve's SteamSetup.exe, see docs/STATUS.md.
set -euo pipefail
cd "$(dirname "$0")/.."
real="$HOME/Library/Application Support/Ironveil"
wine="$real/runtimes/$(plutil -extract id raw -o - runtime/manifest.json)/wine/bin"
work="$PWD/build/winsteam"
steam="$work/prefix/drive_c/Program Files (x86)/Steam"
browser="$steam/bin/cef/cef.win64"
export WINEPREFIX="$work/prefix" WINEDEBUG="${WINEDEBUG:--all}" MVK_CONFIG_LOG_LEVEL=1 ROSETTA_ADVERTISE_AVX=1

if [ "${1:-}" = stop ]; then
  # Asks Steam first, so that it can save, and ends what is left after that.
  "$wine/wine" 'C:\Program Files (x86)\Steam\steam.exe' -shutdown >/dev/null 2>&1 </dev/null & asked=$!
  for _ in $(seq 20); do sleep 1; pgrep -f 'Steam.steam\.exe' >/dev/null || break; done
  "$wine/wineserver" -k || true
  wait "$asked" 2>/dev/null || true
  exit 0
fi
[ -f "$steam/steam.exe" ] || { echo "Steam is not installed in $work/prefix. See docs/STATUS.md, B6."; exit 1; }

# Steam updates bring back Steam's own browser program, so look at every start.
x86_64-w64-mingw32-g++ -O2 -std=c++20 -Wall -Wextra -static -municode -mwindows tools/steam_webhelper.cpp -o "$work/webhelper.exe"
if ! cmp -s "$work/webhelper.exe" "$browser/steamwebhelper.exe"; then
  # Ours is far smaller than Steam's, which has several MB.
  if [ "$(stat -f %z "$browser/steamwebhelper.exe")" -gt 5000000 ]; then
    mv -f "$browser/steamwebhelper.exe" "$browser/steamwebhelper_real.exe"
  fi
  cp "$work/webhelper.exe" "$browser/steamwebhelper.exe"
fi

# Wine gives programs the Mac's fonts under Z:, and Steam's browser waits forever without them. Z: gets only these two
# folders, so that Steam and its games cannot reach the rest of the disk.
fonts="$work/z-fonts"
mkdir -p "$fonts/System/Library" "$fonts/Library"
ln -sfn /System/Library/Fonts "$fonts/System/Library/Fonts"
ln -sfn /Library/Fonts "$fonts/Library/Fonts"
ln -sfn "$fonts" "$WINEPREFIX/dosdevices/z:"

cd "$steam"
exec "$wine/wine" 'C:\Program Files (x86)\Steam\steam.exe' -noverifyfiles "$@"
