#!/bin/bash
# Tests Microsoft's DXBC converter, apart from the engine: scripts/build-dxilconv.sh first. About a minute, results in docs/STATUS.md.
#
# 1. Compiles our test shaders in the older format DXBC, with the compiler of Wine.
# 2. Converts them, the 138 test files of Microsoft and the shaders of the Unity test game to DXIL, then with Apple's converter
#    to Metal.
# 3. Runs our Direct3D 12 tests with the converted shaders instead of ours.
set -euo pipefail
cd "$(dirname "$0")/.."
work=build/dxilconv
rm -rf $work/{hlsl,dxbc,unity,results,shaders}
mkdir -p $work/{hlsl,dxbc,unity,results,shaders}

python3 -I tests/dxilconv/slice.py tests/shaders/compute.hlsl $work/hlsl > $work/names.txt
python3 -I - > $work/compile.txt <<'PYTHON'
import re
names = open("build/dxilconv/names.txt").read().split()
jobs = [(rf"build\dxilconv\hlsl\compute.{n}.hlsl", n, n[-2:], f"compute.{n}") for n in names]
for file in ("triangle", "cube"):
    jobs += [(rf"tests\shaders\{file}.hlsl", f"{stage}_main", stage[0] + "s", f"{file}.{stage}") for stage in ("vertex", "pixel")]
for source, entry, kind, out in jobs:
    print(rf"G:\build\windows-tests\compile_shader.exe G:\{source} {entry} {kind}_5_1 G:\build\dxilconv\dxbc\{out}.dxbc")
PYTHON
scripts/run-in-wine.sh build/tools/run_all.exe 'G:\build\dxilconv\compile.txt' > $work/compile.log 2>&1 || true  # some need shader model 6
echo "$(ls $work/dxbc | wc -l | tr -d ' ') of $(wc -l < $work/compile.txt | tr -d ' ') of our shaders are DXBC now"

arena="build/arena/Ironveil Arena_Data"
if [ -d "$arena" ]; then
  python3 -I tests/dxilconv/unity_shaders.py $work/unity "$arena"/*.assets "$arena/Resources/unity default resources" "$arena/Resources/unity_builtin_extra"
fi
python3 -I tests/dxilconv/convert_all.py $work/results $work/dxbc $work/unity $work/source/projects/dxilconv/test

# The tests take what could not be compiled as DXBC from our own shaders.
cp tests/shaders/compiled/* $work/shaders/
cp $work/results/dxbc/*.dxil $work/shaders/
cmake -B $work/tests -DIRONVEIL_TEST_SHADERS="$PWD/$work/shaders" -DIRONVEIL_WINE_ARCHITECTURES=arm64 > $work/tests.log
cmake --build $work/tests -j6 --target d3d12_{triangle,cube,test,scene_test,compute_test,draw_test,basics_test,memory_test} compare_images check_snapshot >> $work/tests.log
ctest --test-dir $work/tests -R '^d3d12_' -j3 | grep -E 'Passed|Failed|tests passed'
