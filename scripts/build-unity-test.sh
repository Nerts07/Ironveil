#!/bin/bash
# Builds the Unity test game into build/arena (Windows), or build/arena-mac with "mac" as the only argument.
set -euo pipefail
cd "$(dirname "$0")/.."
version="${UNITY_VERSION:-6000.7.1f1}"
unity="/Applications/Unity/Hub/Editor/$version/Unity.app/Contents/MacOS/Unity"
[ -x "$unity" ] || { echo "Unity $version is not installed" >&2; exit 1; }
target=Win64 method=Windows; export ARENA_OUTPUT="$PWD/build/arena"
if [ "${1:-}" = mac ]; then target=OSXUniversal method=Mac; export ARENA_OUTPUT="$PWD/build/arena-mac"; fi
mkdir -p "$ARENA_OUTPUT"
if ! "$unity" -batchmode -nographics -quit -projectPath tests/unity/Arena -buildTarget "$target" \
  -executeMethod "ArenaBuild.$method" -logFile build/unity.log; then
  grep -E 'error CS|Error|ARENA BUILD|licens' build/unity.log | sort -u | head -20 >&2
  exit 1
fi
grep 'ARENA BUILD' build/unity.log
