#!/bin/bash
# Runs a Windows program on our own engine instead of Mullion, in Wine and in a Windows drive of its own.
# Usage: scripts/run-on-engine.sh [NAME=VALUE]... PROGRAM.exe [arguments]
# PROGRAM is one from build/windows-tests, or the path of another one, whose folder is then used as it is.
#
# The program and the engine's files are put into one folder, because Windows looks beside the .exe first.
# ENGINE_FOLDER names that folder, for two runs of one program at the same time. WINEDLLOVERRIDES tells Wine to use
# those files. It may also load its own d3d11.dll and dxgi.dll, which our d3d11.dll passes normal Direct3D 11 on to.
set -euo pipefail
cd "$(dirname "$0")/.."
extra=()
while [[ "${1:-}" == *=* ]]; do extra+=(--env "$1"); shift; done
program="$1"; shift
if [[ "$program" == */* ]]; then files=("$(dirname "$program")"/*); program=$(basename "$program"); else files=("build/windows-tests/$program"); fi
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
folder="$PWD/build/engine-test/${ENGINE_FOLDER:-${program%.exe}}"
export IRONVEIL_HOME="$folder/home"
mkdir -p "$IRONVEIL_HOME"
ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"
cp -cR "${files[@]}" "$folder/"  # with folders, because games have their content in them
cp -c build/wine/* "$folder/"    # last, so that an older copy of the engine beside the program does not win
exec app/.build/debug/ironveil-cli run --env WINEDEBUG=+loaddll --env "WINEDLLOVERRIDES=d3d11,dxgi=n,b;d3d12=n" \
  ${extra[@]+"${extra[@]}"} --share "$PWD" "$folder/$program" "$@"
