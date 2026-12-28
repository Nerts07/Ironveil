#!/bin/bash
# Runs a Windows tool of ours once in Wine, with Mullion. Usage: scripts/run-in-wine.sh [NAME=VALUE]... PROGRAM.exe [arguments]
# The program sees the project as G:. Its Windows drive is in build/tool-home.
set -euo pipefail
cd "$(dirname "$0")/.."
extra=()
while [[ "${1:-}" == *=* ]]; do extra+=(--env "$1"); shift; done
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
export IRONVEIL_HOME="$PWD/build/tool-home"
mkdir -p "$IRONVEIL_HOME"
ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"
exec app/.build/debug/ironveil-cli run ${extra[@]+"${extra[@]}"} --share "$PWD" "$@"
