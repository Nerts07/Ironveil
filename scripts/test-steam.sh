#!/bin/bash
# Checks scripts/steam-download.py with a stand-in for DepotDownloader. Needs no Steam account. A few seconds.
set -euo pipefail
cd "$(dirname "$0")/.."
bad=0
check() { # <name> <words for the stand-in> <options> <text that must appear>...
  local name="$1" mode="$2" option="$3" work output text status=0
  shift 3
  # A copy of the script in a folder of its own, so its build folder is not the real one.
  work="$(mktemp -d "${TMPDIR:-/tmp}/ironveil-steam.XXXXXX")"
  mkdir -p "$work/scripts"
  cp scripts/steam-download.py "$work/scripts/"
  cp tests/steam/fake_depotdownloader.py "$work/tool.py"
  chmod +x "$work/tool.py"
  echo "$mode" >"$work/tool.mode"
  # shellcheck disable=SC2086
  output="$(STEAM_TOOL="$work/tool.py" "$work/scripts/steam-download.py" 480 $option 2>&1)" || status=$?
  for text in "$@" "The sign-in was deleted"; do
    grep -qF "$text" <<<"$output" || { echo "  missing: $text"; status=99; }
  done
  # Two codes of 37 rows of dots, each drawn as 19 lines, for every scan.
  if [ $(($(grep -c '▀' <<<"$output") % 38)) != 0 ]; then echo "  a code was drawn wrongly"; status=99; fi
  if grep -q SecretName <<<"$output"; then echo "  the account name was shown"; status=99; fi
  if [ -e "$work/build/steam/signin" ]; then echo "  the sign-in is still there"; status=99; fi
  if [ -e "$work/outside.txt" ]; then echo "  a file was written outside"; status=99; fi
  if [ "$status" = 99 ]; then echo "FAIL $name"; echo "$output" | grep -v '▀' | sed 's/^/    /'; bad=1; else echo "PASS $name"; fi
  rm -rf "$work"
}
check "downloads the 32-bit version and checks it" "" "" "No 64-bit" "32-bit Windows version: 4 files" "PASS all 4 files" \
  "Downloading: 9%" "Downloading: 31%" "Downloading: 100%" \
  "program: Game.exe" "Steam's own library"
check "takes the 32-bit version when only the data has no processor" "shared" "" "No 64-bit" "PASS all 4 files"
check "continues a stopped download" "" "--pause" "Stopped at 30% on purpose" "PASS all 4 files"
check "asks again when Steam refuses the kept sign-in" "refuse" "" "needs one more scan" "PASS all 4 files"
check "notices a damaged file" "damage" "" "1 of 4 files are missing or wrong, for example data/big.pak"
check "refuses a file outside of the folder" "escape" "" "outside of the game's folder"
check "explains a game that the account does not own" "foreign" "" "does not own the game"
exit "$bad"
