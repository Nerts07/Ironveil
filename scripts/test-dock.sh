#!/bin/bash
# Checks with a stand-in for Steam that its two programs have one icon in the Dock, that a click shows a hidden window, and
# that "Quit" ends both. Needs no Steam account. About half a minute.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
work="$PWD/build/dock-test"
rm -rf "$work"
folder="$work/home/Steam"
mkdir -p "$folder/bin/cef/cef.win64"
export IRONVEIL_APP_NAME_LIBRARY="$work/app_name.dylib"
scripts/build-app-name.sh "$IRONVEIL_APP_NAME_LIBRARY"
swift build --package-path app --product ironveil-cli >"$work/build.log" 2>&1 || { cat "$work/build.log"; exit 1; }
cli="$(swift build --package-path app --show-bin-path)/ironveil-cli"
swiftc tests/tools/dock.swift -o "$work/dock"
x86_64-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -static -municode -mwindows tests/windows/two_programs.cpp -o "$folder/steam.exe"
cp "$folder/steam.exe" "$folder/bin/cef/cef.win64/steamwebhelper_real.exe"
ln -s "$real/runtimes" "$work/home/runtimes"
ln -s "$real/templates" "$work/home/templates"
export IRONVEIL_HOME="$work/home"
# A name that no real program has. The library entry is made first, because the app takes the name of a game from there.
name="Dock Test"
python3 -I - "$work/home/library.json" "$folder/steam.exe" "$work/home" "$name" <<'PY'
import json, pathlib, sys
file, program, shared, name = sys.argv[1:]
url = lambda path: pathlib.Path(path).as_uri()
json.dump({"version": 1, "games": [{
    "id": "00000000-0000-4000-8000-000000000001", "name": name, "executable": url(program), "sharedFolder": url(shared) + "/",
    "added": 0, "settings": {"arguments": []}}]}, open(file, "w"))
PY

"$cli" run "$folder/steam.exe" >"$work/run.log" 2>&1 & job=$!
# macOS does not report a covered window that goes away, so that is the harder case.
"$work/dock" cover 60 & cover=$!
trap 'kill "$cover" 2>/dev/null || true; "$cli" stop "$folder/steam.exe" >/dev/null 2>&1 || true' EXIT
steps="" last="?" end=$((SECONDS + 45))
program() { ps -wwo command= -p "$1" 2>/dev/null | grep -q webhelper && echo browser || echo steam; }
while [ "$SECONDS" -lt "$end" ]; do
  now=""
  for id in $("$work/dock" list "$name"); do now="$now$(program "$id") "; done
  if [ "$now" != "$last" ]; then steps="$steps[${now% }]"; last="$now"; fi
  # First the loading window, then only the browser, the window once more, and again only the browser.
  case "$steps" in *"[browser]"*steam*"[browser]") break ;; esac
  sleep 0.25
done
bad=0
case "$steps" in
  *"[steam]"*"[browser]"*steam*"[browser]") echo "PASS one icon: $steps" ;;
  *) echo "FAIL one icon: $steps"; bad=1 ;;
esac
windows() { # <number>: waits until so many windows are on the screen
  local i
  for i in $(seq 40); do [ "$("$work/dock" windows "$name")" = "$1" ] && return 0; sleep 0.25; done
  return 1
}
if windows 0 && "$work/dock" click "$name" && windows 1; then echo "PASS click: the hidden window came back"
else echo "FAIL click: $("$work/dock" windows "$name") windows on the screen"; bad=1; fi
"$work/dock" quit "$name" || true
begin=$SECONDS
while kill -0 "$job" 2>/dev/null && [ $((SECONDS - begin)) -lt 20 ]; do sleep 0.25; done
if ! kill -0 "$job" 2>/dev/null && grep -q '^ENDED browser starts=1.\{0,1\}$' "$work/run.log"; then
  echo "PASS quit: both programs ended after $((SECONDS - begin)) s, and the browser was not started again"
else
  echo "FAIL quit, see $work/run.log"; bad=1
fi
exit "$bad"
