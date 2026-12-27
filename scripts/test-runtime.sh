#!/bin/bash
# Runs the DX11 and DX12 test programs through the pinned runtime, each in a prefix of its own and at the same time.
# Usage: scripts/test-runtime.sh [seconds]    (default 8)
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
root="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
id=$(plutil -extract id raw -o - "$here/runtime/manifest.json")
wine="$root/runtimes/$id/wine"
graphics="$root/runtimes/$id/graphics"
seconds="${1:-8}"
work="$here/build/runtime-test"
template="$work/template-$id"

[ -x "$wine/bin/wine" ] || { echo "run scripts/fetch-runtime.sh first" >&2; exit 1; }
"$here/scripts/build-windows-tests.sh"
mkdir -p "$work"

if [ ! -f "$template/.ready" ]; then
  rm -rf "$template"
  mkdir -p "$template"
  WINEPREFIX="$template" WINEDEBUG=-all "$wine/bin/wine" wineboot --init >"$work/wineboot.log" 2>&1
  WINEPREFIX="$template" "$wine/bin/wineserver" -w
  # Keep the prefix away from the rest of the disk: no Z: drive, and no links into the Mac home folder.
  rm -f "$template/dosdevices/z:"
  find "$template/drive_c/users" -type l | while IFS= read -r link; do rm "$link"; mkdir "$link"; done
  touch "$template/.ready"
fi

run() { # <name> [options]
  local name=$1 prefix="$work/prefix-$1" log="$work/$1.log" status=0
  shift
  rm -rf "$prefix"
  cp -cR "$template" "$prefix"
  mkdir -p "$prefix/drive_c/ironveil/logs" "$work/cache-$name"
  ln -s "$here/build/windows-tests" "$prefix/dosdevices/g:"
  WINEPREFIX="$prefix" WINEDEBUG=+loaddll MTL_DEBUG_LAYER=1 MULLION_LOG_PATH='C:\ironveil\logs' \
    MULLION_SHADER_CACHE_PATH="$work/cache-$name" \
    "$wine/bin/wine" "G:\\$name.exe" --seconds "$seconds" "$@" >"$log" 2>&1 || status=$?
  WINEPREFIX="$prefix" "$wine/bin/wineserver" -w
  return "$status"
}

check() { # <name> <exit status> <dll>
  local log="$work/$1.log" bad=0 dll
  [ "$2" = 0 ] || { echo "  exit status $2"; bad=1; }
  [ "$(grep -c '^PASS pixels' "$log")" -ge 2 ] || { echo "  expected two passing pixel checks"; bad=1; }
  grep -q '^DONE' "$log" || { echo "  the program did not finish"; bad=1; }
  # winemetal.dll exists only in Mullion, and every loaded file must be byte-identical to the pinned release.
  for dll in winemetal dxgi "$3"; do
    grep -qiE "Loaded .*\\\\$dll\.dll" "$log" || { echo "  $dll.dll was not loaded"; bad=1; }
    cmp -s "$graphics/x86_64-windows/$dll.dll" "$wine/lib/wine/x86_64-windows/$dll.dll" ||
      { echo "  $dll.dll in the runtime is not Mullion's"; bad=1; }
  done
  if grep -qiE 'failed assertion|validation error' "$log"; then echo "  Metal validation reported an error"; bad=1; fi
  if [ "$bad" = 0 ]; then echo "PASS $1: $(grep '^frames=' "$log")"; else echo "FAIL $1, see $log"; fi
  return "$bad"
}

run d3d11_triangle --resize & first=$!
run d3d12_triangle --resize & second=$!
first_status=0; second_status=0; failed=0
wait "$first" || first_status=$?
wait "$second" || second_status=$?
check d3d11_triangle "$first_status" d3d11 || failed=1
check d3d12_triangle "$second_status" d3d12 || failed=1
exit "$failed"
