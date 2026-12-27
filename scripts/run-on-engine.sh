#!/bin/bash
# Runs a Windows program on our own engine instead of Mullion, in Wine and in a Windows drive of its own.
# Usage: scripts/run-on-engine.sh [NAME=VALUE]... PROGRAM.exe [arguments]    (PROGRAM from build/windows-tests)
#
# The program and the engine's files are put into one folder, because Windows looks beside the .exe first.
# ENGINE_FOLDER names that folder, for two runs of one program at the same time. WINEDLLOVERRIDES tells Wine to use those files and never its own.
set -euo pipefail
cd "$(dirname "$0")/.."
extra=()
while [[ "${1:-}" == *=* ]]; do extra+=(--env "$1"); shift; done
program="$1"; shift
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
folder="$PWD/build/engine-test/${ENGINE_FOLDER:-${program%.exe}}"
export IRONVEIL_HOME="$folder/home"
mkdir -p "$IRONVEIL_HOME"
ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"
cp -c build/wine/* "$folder/"
cp "build/windows-tests/$program" "$folder/"
exec app/.build/debug/ironveil-cli run --env WINEDEBUG=+loaddll --env "WINEDLLOVERRIDES=d3d12,dxgi=n" \
  ${extra[@]+"${extra[@]}"} --share "$PWD" "$folder/$program" "$@"
