#!/bin/bash
# Starts a copy of the player's Steam for Windows on Wine for ARM64, without Rosetta. Step R2 in docs/STATUS.md.
# The first start makes the copy, in build/arm64/home. It shares its data with the original, which is only read.
# Usage: scripts/steam-arm64.sh [options for Steam]      ("-applaunch 70" starts Half-Life)
#        scripts/steam-arm64.sh stop
# ARM64_ENV="A=1 B=2" adds variables. ARM64_RULES replaces the rules for Mach9, see the README of github.com/athei/mach9.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
work="$PWD/build/arm64" real="$HOME/Library/Application Support/Ironveil"
home="$work/home" id=wine-mach9-0.9.1-arm64
[ -d "$work/template" ] || { echo "Run scripts/test-arm64.sh first" >&2; exit 2; }

if [ ! -f "$home/library.json" ]; then
  old="$(plutil -convert json -o - "$real/library.json" | /usr/bin/python3 -I -c 'import json, sys; print(next(g["id"] for g in json.load(sys.stdin)["games"] if g["kind"] == "steam"))')"
  from="$real/games/$old/prefix"
  if pgrep -f 'C:\\Program Files \(x86\)\\Steam\\steam.exe' >/dev/null; then echo "Quit Steam for Windows first" >&2; exit 1; fi
  rm -rf "$home"
  mkdir -p "$home/runtimes/$id" "$home/templates"
  ln -s "$work/runtime/wine" "$home/runtimes/$id/wine"
  # The app's code asks for a manifest. Nothing is downloaded with this one, because the runtime is already there.
  /usr/bin/python3 -I - "$id" "$home/runtimes/$id/manifest.json" <<'END'
import json, sys
name, path = sys.argv[1:]
part = {"version": "0.9.1", "file": "wine-v0.9.1-macos-arm64.tar.xz", "license": "Zlib and LGPL-2.1-or-later",
        "url": "https://github.com/athei/mach9/releases/download/v0.9.1/wine-v0.9.1-macos-arm64.tar.xz",
        "sha256": "408cb73cd4108881a0891a9e7379a4ba23026f91cc422d51c159e96a2780d05e"}
json.dump({"id": name, "arch": "arm64", "wine": part, "graphics": part}, open(path, "w"), indent=2)
END
  cp "$home/runtimes/$id/manifest.json" "$home/manifest.json"
  cp runtime/steam.json "$home/steam.json"
  cp -Rc "$work/template" "$home/templates/$id"
  folder="$home/games/11111111-0000-4000-8000-000000000064"
  mkdir -p "$folder"
  cp -Rc "$work/template" "$folder/prefix"
  cp -Rc "$from/drive_c/Program Files (x86)/Steam" "$folder/prefix/drive_c/Program Files (x86)/Steam"
  cp -Rc "$from/drive_c/Program Files (x86)/Common Files/Steam" "$folder/prefix/drive_c/Program Files (x86)/Common Files/Steam"  # its service
  cp -Rc "$from/drive_c/users/$USER/AppData/Local/Steam" "$folder/prefix/drive_c/users/$USER/AppData/Local/Steam"
  /usr/bin/python3 -I - "$real/library.json" "$from" "$folder" "$home/library.json" <<'END'
import json, pathlib, re, sys
library, old, folder, new = map(pathlib.Path, sys.argv[1:])
# Everything of Valve in the registry, and nothing of the other Wine.
wanted = re.compile(r"\[(Software\\\\(Wow6432Node\\\\)?Valve|Software\\\\Classes\\\\steam|System\\\\ControlSet001\\\\Services\\\\Steam|"
                    r"Software\\\\(Wow6432Node\\\\)?Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\Steam)", re.I)
for name in ("user.reg", "system.reg"):
    sections = re.split(r"\n(?=\[)", (old / name).read_text("utf-8", "surrogateescape"))
    with open(folder / "prefix" / name, "a", encoding="utf-8", errors="surrogateescape") as file:
        for section in sections:
            if wanted.match(section): file.write("\n" + section.rstrip("\n") + "\n")
steam = next(game for game in json.loads(library.read_text())["games"] if game["kind"] == "steam")
place = (folder / "prefix/drive_c/Program Files (x86)/Steam").as_uri()
steam |= {"id": folder.name, "executable": place + "/steam.exe", "sharedFolder": place + "/"}
new.write_text(json.dumps({"version": 1, "games": [steam]}, indent=2))
END
fi

swift build --package-path app --product ironveil-cli >"$work/cli.log" 2>&1 || { cat "$work/cli.log"; exit 1; }
cli="$(swift build --package-path app --show-bin-path)/ironveil-cli"
[ -f "$work/steam_webhelper.exe" ] || scripts/build-steam-helper.sh "$work/steam_webhelper.exe"
export IRONVEIL_HOME="$home" IRONVEIL_MANIFEST="$home/manifest.json" IRONVEIL_STEAM_HELPER="$work/steam_webhelper.exe"
if [ "${1:-}" = stop ]; then exec "$cli" stop steam; fi
scripts/build-driver.sh "$work/driver"  # see docs/DECISIONS.md, 65
export IRONVEIL_DRIVER="$work/driver"
extra=()
if [ -n "${ARM64_RULES:-}" ]; then extra+=(--env "WINE_COMPATDB=$ARM64_RULES"); fi
for pair in ${ARM64_ENV:-}; do extra+=(--env "$pair"); done
exec "$cli" steam ${extra[@]+"${extra[@]}"} "$@"
