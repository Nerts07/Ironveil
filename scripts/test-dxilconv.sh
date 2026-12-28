#!/bin/bash
# Converts many DXBC shaders to DXIL and then to Metal, each in a process of its own, and counts what fails. A few seconds.
# scripts/build-dxilconv.sh first. Results in docs/STATUS.md. Whether the shaders also do the right thing, the normal tests of
# the engine check: the ones with dxbc in their name.
set -euo pipefail
cd "$(dirname "$0")/.."
work=build/dxilconv
rm -rf $work/{unity,results}
mkdir -p $work/{unity,results}

arena="build/arena/Ironveil Arena_Data"  # from scripts/build-unity-test.sh. Unity uses Microsoft's compiler
if [ -d "$arena" ]; then
  python3 -I tests/dxilconv/unity_shaders.py $work/unity "$arena"/*.assets "$arena/Resources/unity default resources" "$arena/Resources/unity_builtin_extra"
fi
python3 -I tests/dxilconv/convert_all.py $work/results tests/shaders/compiled/dxbc $work/unity $work/source/projects/dxilconv/test
