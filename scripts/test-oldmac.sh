#!/bin/bash
# Runs 32-bit Mac programs through the app's own code: the test triangle, and AssaultCube when it is there.
# Downloads 32Silicon (17 MB) only when no copy with the right checksum is on this Mac yet. About half a minute.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
work="$PWD/build/oldmac-test"
file="$(plutil -extract file raw -o - runtime/mac32.json)"
rm -rf "$work"
mkdir -p "$work"
scripts/build-mac32-test.sh >"$work/build.log" 2>&1 || { cat "$work/build.log"; exit 1; }
swift build --package-path app --product ironveil-cli >>"$work/build.log" 2>&1 || { cat "$work/build.log"; exit 1; }
cli="$(swift build --package-path app --show-bin-path)/ironveil-cli"
bad=0
report() { if [ "$1" = 0 ]; then echo "PASS $2"; else echo "FAIL $2, see $work"; bad=1; fi; }
# The processes of one test home. Each game has a copy of 32Silicon there. ps shows the name of the old game instead, so ask
# which processes run that copy. Others, such as Spotlight, may only read it, so they do not count.
running() { lsof -a -d txt -t -- "$work/$1"/games/*/player/*/*"("* 2>/dev/null || true; }

for home in triangle assaultcube; do
  mkdir -p "$work/$home/downloads"
  if [ -f build/mac32/download/32Silicon.app.zip ]; then cp -c build/mac32/download/32Silicon.app.zip "$work/$home/downloads/$file"; fi
done

triangle() {
  local log="$work/triangle.log" status=0 before after
  before="$(find build/mac32/Triangle.app -type f -exec shasum {} +)"
  IRONVEIL_HOME="$work/triangle" "$cli" run build/mac32/Triangle.app 3 >"$log" 2>&1 || status=$?
  after="$(find build/mac32/Triangle.app -type f -exec shasum {} +)"
  local left; left="$(running triangle)"
  [ "$status" = 0 ] || echo "  it ended with status $status"
  [ "$(grep -c '^PASS pixels' "$log")" = 2 ] && grep -q '^DONE' "$log" || { echo "  wrong pixels, or it did not finish"; status=1; }
  [ "$before" = "$after" ] || { echo "  the files of the app have changed"; status=1; }
  [ -z "$left" ] || { echo "  still running: $(ps -o pid=,comm= -p $left | tr '\n' ';')"; status=1; }
  return "$status"
}

assaultcube() {
  # The launcher starts the game as a process of its own and ends. Click its Play button, then stop the game from outside.
  local app=build/mac32/assaultcube/game/AssaultCube.app log="$work/assaultcube.log" home="$work/assaultcube" status=0 player
  IRONVEIL_HOME="$home" "$cli" run --env S32_NO_NETWORK=1 --env S32_MUTE=1 --env S32_PRESENT_STATS=1 \
    --env "S32_INPUT_SCRIPT=3.5:move:605,624;4:down:605,624;4.3:up:605,624" "$app" >"$log" 2>&1 & player=$!
  sleep 14
  grep -q 'present fps' "$home"/games/*/logs/mac.log || { echo "  the launcher did not start the game"; status=1; }
  [ "$(running assaultcube | wc -l)" -eq 1 ] || { echo "  expected one process, the game without its launcher"; status=1; }
  kill -0 "$player" 2>/dev/null || { echo "  the end of the launcher was taken for the end of the game"; status=1; }
  IRONVEIL_HOME="$home" "$cli" stop "$app"
  [ -z "$(running assaultcube)" ] || { echo "  a process is left after stopping"; status=1; }
  wait "$player" || true
  # macOS keeps the launcher's window position in the user's own Library, under the name of the game's copy.
  local settings; settings="$(cd "$home"/games/*/player/*/ && ls | grep '(')"
  rm -f "$HOME/Library/Preferences/$settings.plist"
  [ -n "$(find "$home"/games/*/home -name saved.cfg)" ] || { echo "  its settings are not in its own home"; status=1; }
  return "$status"
}

triangle & first=$!
if [ -d build/mac32/assaultcube/game/AssaultCube.app ]; then assaultcube & second=$!; else second=; echo "note: no AssaultCube, so launchers were not tested"; fi
status=0; wait "$first" || status=$?
report "$status" "triangle: right pixels, unchanged app, nothing left: $(grep '^frames=' "$work/triangle.log" || true)"
if [ -n "$second" ]; then
  status=0; wait "$second" || status=$?
  report "$status" "AssaultCube: started by its launcher, stopped, settings in its own home"
fi
exit "$bad"
