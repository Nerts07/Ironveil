#!/bin/bash
# Runs our Windows test programs with Wine for ARM64, which needs no Rosetta. Outside the app, see docs/DECISIONS.md, 64.
# Needs Mach9's Wine, unpacked into build/arm64/runtime, see docs/ENVIRONMENT.md. Its files stay as they are.
# Usage: scripts/test-arm64.sh [starts]    (default 40 starts of each, about three minutes. 0: only the first part)
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
starts="${1:-40}"
work="$PWD/build/arm64"
wine="$work/runtime/wine"
programs="$PWD/build/windows-tests"
[ -x "$wine/bin/wine" ] || { echo "Wine for ARM64 is missing, see docs/ENVIRONMENT.md" >&2; exit 2; }
codesign --verify --deep --strict "$wine/wine.app" || { echo "FAIL Wine's files have changed" >&2; exit 1; }
scripts/build-windows-tests.sh >"$work/build.log" 2>&1 || { cat "$work/build.log"; exit 1; }
scripts/build-driver.sh "$work/driver"  # ours, see docs/DECISIONS.md, 65
clean=(env -i "HOME=$HOME" "USER=$USER" "LOGNAME=$USER" "TMPDIR=${TMPDIR:-/tmp}" PATH=/usr/bin:/bin:/usr/sbin:/sbin LANG=en_US.UTF-8)

# One Windows drive to copy from. Like those of the app, it leads to nothing on the Mac.
template="$work/template"
if [ ! -d "$template" ]; then
  rm -rf "$template.new"
  "${clean[@]}" "WINEPREFIX=$template.new" WINEDEBUG=-all "$wine/bin/wine" wineboot --init >"$work/template.log" 2>&1
  "${clean[@]}" "WINEPREFIX=$template.new" "$wine/bin/wineserver" -w
  rm "$template.new/dosdevices/z:"
  find "$template.new/drive_c/users" -type l | while read -r link; do rm "$link"; mkdir "$link"; done
  mv "$template.new" "$template"
fi
prefix() { # <folder>
  rm -rf "$1"
  mkdir -p "$1"
  cp -Rc "$template" "$1/prefix"
  ln -sfn "$programs" "$1/prefix/dosdevices/g:"
  cp "$work"/driver/aarch64-windows/*.drv "$1/prefix/drive_c/windows/system32/"
  cp "$work"/driver/i386-windows/*.drv "$1/prefix/drive_c/windows/syswow64/"
  printf '\n[Software\\\\Wine\\\\Drivers] 1\n"Graphics"="ironveil,mac"\n' >>"$1/prefix/user.reg"
}

# Mach9 draws OpenGL with Mesa, whose glColor3f keeps the old transparency in some places. Apple's OpenGL does not.
apple() { echo "WINE_COMPATDB=exe=$1.exe;opengl=cgl"; }

run() { # <name> <NAME=value or -> <program> [arguments]
  local folder="$work/$1" log="$work/$1.log" extra="$2" program="$3" status=0
  shift 3
  prefix "$folder"
  [ "$extra" != - ] || extra=IRONVEIL_NOTHING=1
  (cd "$programs" && "${clean[@]}" "WINEPREFIX=$folder/prefix" WINEDEBUG=+loaddll MTL_DEBUG_LAYER=1 "WINEDLLPATH=$work/driver" IRONVEIL_LOG=info "$extra" \
    "$wine/bin/wine" "G:\\$program.exe" "$@") >"$log" 2>&1 || status=$?
  "${clean[@]}" "WINEPREFIX=$folder/prefix" "$wine/bin/wineserver" -w
  rm -rf "$folder"
  # Programs without a window need no driver.
  case "$program" in free_code*) ;; *) grep -q 'driver: ready' "$log" || { echo "FAIL $program: our driver is not loaded, see $log"; return 1; } ;; esac
  case "$program" in opengl_calls*) grep -q 'bundle gl: ready' "$log" || { echo "FAIL $program: OpenGL calls are not collected, see $log"; return 1; } ;; esac
  if [ "$status" = 0 ] && grep -q '^PASS' "$log" && ! grep -qE '^FAIL|failed assertion|validation error' "$log"; then
    echo "PASS $folder" | sed "s|$work/||; s|\$| $(grep -E '^frames=' "$log" | head -1)|"
  else echo "FAIL ${folder##*/}: status $status, see $log"; return 1; fi
}

# Notes every process of this Wine that Rosetta translates. macOS marks those with the flag 0x20000 (P_TRANSLATED).
touch "$work/watching"
: >"$work/processes.log"
while [ -e "$work/watching" ]; do ps -axo flags=,pid=,comm= | grep -E '\.exe|wineserver|runtime/wine' >>"$work/processes.log" || true; sleep 0.5; done &
trap 'rm -f "$work/watching"' EXIT

triangle=(--seconds 5 --resize)
jobs=()
run dx11 - d3d11_triangle "${triangle[@]}" & jobs+=($!)
run dx11-32 - d3d11_triangle_32 "${triangle[@]}" & jobs+=($!)
run dx12 - d3d12_triangle "${triangle[@]}" & jobs+=($!)
run dx12-mullion 'WINE_COMPATDB=exe=d3d12_triangle.exe;dxgi=dxmt-mullion' d3d12_triangle "${triangle[@]}" & jobs+=($!)
failed=0
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
jobs=()
run dx9 - d3d9_triangle --seconds 3 & jobs+=($!)
run dx9-32 - d3d9_triangle_32 --seconds 3 & jobs+=($!)
run dx8-32 - d3d8_triangle_32 --seconds 3 & jobs+=($!)
run opengl "$(apple opengl_triangle)" opengl_triangle --seconds 3 & jobs+=($!)
run opengl-32 "$(apple opengl_triangle_32)" opengl_triangle_32 --seconds 3 & jobs+=($!)
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
jobs=()
run opengl-calls-32 "$(apple opengl_calls_32)" opengl_calls_32 & jobs+=($!)
run frees-code-32 - free_code_32 & jobs+=($!)
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
# Tells us when Mesa's fault is gone. It is no reason to fail, because we do not use it.
if run opengl-calls-mesa - opengl_calls_32 >/dev/null; then echo "note: Mesa's OpenGL is right now, too"
else echo "note: Mesa's OpenGL still has its fault with glColor3f, as known"; fi

# The names in the Dock, through the app's own code. Like Steam, the first program has a window and starts a game from its folder.
# That one is only a launcher without a window, and starts the real game.
names() {
  local home="$work/names-home" id=wine-mach9-0.9.1-arm64 folder="$work/names-home/share/steamapps/common/Game 冒険 2" log="$work/names.log"
  swift build --package-path app --product ironveil-cli >"$work/cli.log" 2>&1 || { cat "$work/cli.log"; return 1; }
  rm -rf "$home"
  mkdir -p "$home/runtimes/$id" "$home/templates" "$folder"
  ln -s "$wine" "$home/runtimes/$id/wine"
  cp -Rc "$template" "$home/templates/$id"
  python3 -I -c 'import json, sys; part = {"version": "0", "file": "-", "url": "https://localhost/", "sha256": "-", "license": "-"}
json.dump({"id": sys.argv[1], "arch": "arm64", "wine": part, "graphics": part}, sys.stdout)' "$id" >"$home/manifest.json"
  cp "$home/manifest.json" "$home/runtimes/$id/"
  cp "$programs/start_program.exe" "$home/share/My Store.exe"
  cp "$programs/start_program.exe" "$folder/launcher.exe"
  cp "$programs/d3d11_triangle.exe" "$folder/"
  IRONVEIL_HOME="$home" IRONVEIL_MANIFEST="$home/manifest.json" IRONVEIL_DRIVER="$work/driver" "$(swift build --package-path app --show-bin-path)/ironveil-cli" run \
    "$home/share/My Store.exe" window 'G:\steamapps\common\Game 冒険 2\launcher.exe' hidden 'G:\steamapps\common\Game 冒険 2\d3d11_triangle.exe' --seconds 5 >"$log" 2>&1 &
  local job=$! seen="$work/names-seen.log" status=0 name
  : >"$seen"
  # The Dock shows the name of the app's folder.
  while kill -0 "$job" 2>/dev/null; do lsappinfo list | sed -nE 's|^ *bundle path="/.*/([^/]*)\.app"$|\1|p' >>"$seen"; sleep 0.5; done
  wait "$job" || { echo "FAIL names: the program ended with an error, see $log"; status=1; }
  for name in "My Store" "Game 冒険 2"; do grep -qxF "$name" "$seen" || { echo "FAIL names: macOS never showed \"$name\", see $seen"; status=1; }; done
  if grep -qx 'wine' "$seen"; then echo "FAIL names: a program was called \"wine\""; status=1; fi
  [ "$status" = 1 ] || { echo "PASS names: each program has its own, also behind a launcher"; rm -rf "$home"; }
  return "$status"
}
names || failed=1

if [ "$starts" -gt 0 ]; then
  rows=(dx9-32=d3d9_triangle_32.exe dx8-32=d3d8_triangle_32.exe "opengl-32=opengl_triangle_32.exe,$(apple opengl_triangle_32)" dx11-32=d3d11_triangle_32.exe
    dx9-64=d3d9_triangle.exe "opengl-64=opengl_triangle.exe,$(apple opengl_triangle)" dx11-64=d3d11_triangle.exe dx12-64=d3d12_triangle.exe
    frees-code-32=free_code_32.exe frees-code-64=free_code.exe)
  for row in "${rows[@]}"; do prefix "$work/starts/${row%%=*}"; done
  rows=("${rows[@]/%/,WINEDLLPATH=$work/driver}")
  /usr/bin/python3 -I tests/wine/many_starts.py "$wine" "$work/starts" "$programs" "$starts" 4 "${rows[@]}" || failed=1
  rm -rf "$work"/starts/*/prefix  # the logs of failed starts stay
fi

rm "$work/watching"
wait
seen="$(wc -l <"$work/processes.log" | tr -d ' ')"
translated="$(awk '{ digit = substr("00000" $1, length($1) + 1, 1); if (digit ~ /[2367abefABEF]/) print }' "$work/processes.log")"
if [ "$seen" = 0 ]; then echo "FAIL saw no process of Wine"; failed=1
elif [ -n "$translated" ]; then echo "FAIL Rosetta translates:"; echo "$translated" | sort -u | head; failed=1
else echo "PASS no Rosetta: looked at Wine's processes $seen times"; fi
codesign --verify --deep --strict "$wine/wine.app" || { echo "FAIL Wine's files have changed"; failed=1; }
exit "$failed"
