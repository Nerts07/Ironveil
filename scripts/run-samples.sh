#!/bin/bash
# Runs Microsoft's Direct3D 12 samples, several at once, and saves some of their pictures.
# Usage: scripts/run-samples.sh mullion|engine [NAME=VALUE]... [sample]...    (default: all that are built)
#        scripts/run-samples.sh compare [sample]...
# Pictures and logs go to build/samples/out/<mullion or engine>. Prints one line for each sample. "compare" then says
# which samples pass on our engine: they end by themselves, without an error in our log, and their pictures are the same
# as those of Mullion, which has nothing to do with our code.
set -uo pipefail
cd "$(dirname "$0")/.."
engine="$1"; shift
[[ "$engine" =~ ^(mullion|engine|compare)$ ]] || { sed -n 3,4p "$0"; exit 2; }
settings=()
while [[ "${1:-}" == *=* ]]; do settings+=("$1"); shift; done
bin=build/samples/bin
out=build/samples/out/$engine
[ -d "$bin" ] || { echo "run scripts/build-samples.sh first" >&2; exit 2; }
if [ $# -gt 0 ]; then names=("$@"); else
  names=()
  for exe in "$bin"/*/*.exe; do
    # Mullion fills 5 GB with this one, and nothing is compared with its pictures, see judge.
    [ "$engine/$(basename "$exe" .exe)" = mullion/D3D12Residency ] || names+=("$(basename "$exe" .exe)")
  done
fi

# Pictures to save, and keys that show the other modes of a sample: "20:0x31" presses the 1 before picture 20.
modes() { # <sample>
  case "$1" in
  D3D12Fullscreen) echo "3,60,90,150 20:0x20,75:0x27,110:0x20" ;;                 # full screen, another resolution, back
  D3D12HDR) echo "3,40,90 20:0x22,60:0x22" ;;                                     # 8, 10 and 16 bits
  D3D12ExecuteIndirect) echo "3,60,120 30:0x20,90:0x20" ;;                        # without and with culling
  D3D12SmallResources) echo "3,60,120 30:0x20,90:0x20" ;;                         # committed and placed textures
  D3D12SM6WaveIntrinsics) echo "5,15,25,35,45,55,65,75,85 10:0x32,20:0x33,30:0x34,40:0x35,50:0x36,60:0x37,70:0x38,80:0x39" ;;  # nine ways
  # Clears its library twice, the second time after a change to single cached pipelines. A new effect sleeps for half a
  # second before it is shown, so the pictures are far from that moment. Then it switches two effects off.
  D3D12PipelineStateCache) echo "3,30,140,160,280,300 20:0x43,145:0x4d,150:0x43,285:0x31,290:0x32" ;;
  D3D12nBodyGravity) echo "20,40,60 -" ;;                                         # after 25, 50 and 75 steps of its simulation
  D3D12Residency) echo "40,60,80 -" ;;                                            # it loads for a while, and goes on to 8 GB
  *) echo "3,60,150 -" ;;
  esac
}

judge() { # <sample> <number of the picture>. Prints what was found, and fails when the picture is wrong
  local theirs="build/samples/out/mullion/$1-$2.raw" ours="build/samples/out/engine/$1-$2.raw"
  case "$1-$2" in
  # Mullion draws another number of textures, because it does not keep to its budget, and sometimes loses the device. So
  # every texture is compared with the colour that the sample gives it.
  D3D12Residency-*) python3 -I tests/samples/check_formula.py residency "$ours" 2>&1 ;;
  # Mullion says that it can show HDR and we do not, so the sample draws other colours with 10 bits.
  D3D12HDR-40) python3 -I tests/samples/check_formula.py hdr "$ours" "${ours/-40/-90}" 2>&1 ;;
  # The first two columns of effects meet inside this column of pixels, at 426.67. Direct3D gives its middle, at 426.5,
  # to the left one. Mullion leaves it black.
  D3D12PipelineStateCache-*) "$tool" "$theirs" "$ours" 426 ;;
  *) "$tool" "$theirs" "$ours" ;;
  esac
}

if [ "$engine" = compare ]; then
  tool=build/samples/obj/compare_pictures
  [ "$tool" -nt tests/samples/compare_pictures.cpp ] || clang++ -std=c++20 -O2 -Wall -Wextra tests/samples/compare_pictures.cpp -o "$tool" || exit 1
  bad=0
  for name in "${names[@]}"; do
    log=build/samples/out/engine/$name.log
    word=pass
    notes=()
    equal=0
    read -r frames _ <<<"$(modes "$name")"
    for number in ${frames//,/ }; do
      line=$(judge "$name" "$number") || word=FAIL
      if [ "$line" = equal ]; then equal=$((equal + 1)); else notes+=("picture $number: $line"); fi
    done
    grep -qa '^DONE' "$log" 2>/dev/null || { word=FAIL; notes=("it did not end by itself"); }
    line=$(grep -a '^MESSAGE' "$log" 2>/dev/null | tr -d '\r' | cut -c9-) && { word=FAIL; notes=("it says: $line"); }
    ! grep -a 'ironveil: error' "$log" 2>/dev/null | head -1 | grep . || word=FAIL
    [ $word = FAIL ] && bad=1
    printf '%-4s %-25s %s\n' "$word" "$name" "$([ $equal -gt 0 ] && echo "$equal pictures equal")"
    [ ${#notes[@]} -gt 0 ] && printf '       %s\n' "${notes[@]}"
  done
  exit $bad
fi

mkdir -p "$out"
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"

run() { # <sample>
  local name="$1" log="$out/$1.log" status started=$SECONDS home="$PWD/build/samples/home/$1" prefix
  [ "$engine" = engine ] && home="$PWD/build/engine-test/$1/home"
  local frames keys
  read -r frames keys <<<"$(modes "$name")"
  local environment=("SAMPLE_OUT=G:\\${out//\//\\}\\$name" "SAMPLE_FRAMES=${SAMPLE_FRAMES:-$frames}")
  [ "$keys" = - ] || environment+=("SAMPLE_KEYS=$keys")
  [ "$name" = D3D12Residency ] && environment+=("IRONVEIL_BUDGET=600")  # MB, so that it must move textures away early
  [ "$name" = D3D12nBodyGravity ] && environment+=("SAMPLE_STEPS=25")  # it calculates on a thread of its own
  environment+=(${settings[@]+"${settings[@]}"})  # what the caller wants comes last and wins
  rm -f "$out/$name"-*.raw "$log" "$home/program"/*.cache "$PWD/build/engine-test/$name"/*.cache  # the samples write these
  if [ "$engine" = engine ]; then
    ENGINE_FOLDER="$name" scripts/run-on-engine.sh IRONVEIL_LOG=info "${environment[@]}" "$bin/$name/$name.exe" >"$log" 2>&1 & 
  else
    export IRONVEIL_HOME="$home"
    # Samples write files into their folder, so each engine gets a copy of its own.
    mkdir -p "$home" "$home/program"
    cp -c "$bin/$name"/* "$home/program/"
    ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
    ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"
    local extra=()
    for setting in "${environment[@]}"; do extra+=(--env "$setting"); done
    app/.build/debug/ironveil-cli run --env WINEDEBUG=+loaddll "${extra[@]}" --share "$PWD" "$home/program/$name.exe" >"$log" 2>&1 &
  fi
  local job=$!
  local late=
  while kill -0 $job 2>/dev/null; do
    if [ $((SECONDS - started)) -ge "${SAMPLE_SECONDS:-45}" ]; then
      # Ends everything in this sample's own Windows drive, and nothing else.
      for prefix in "$home"/games/*/prefix; do WINEPREFIX="$prefix" "$real"/runtimes/*/wine/bin/wineserver -k 2>/dev/null; done
      late="TIMEOUT "
      break
    fi
    sleep 0.2
  done
  wait $job
  status=$?
  local pictures
  pictures=$(ls "$out/$name"-*.raw 2>/dev/null | wc -l | tr -d ' ')
  printf '%-28s status %-3s %s pictures, %2ss  %s\n' "$name" "$status" "$pictures" $((SECONDS - started)) \
    "$late$(grep -aE 'terminate called|what\(\)|CAPTURE FAILED|PRESENT FAILED|MESSAGE|crashed' "$log" | tr -d '\r' | sort -u | tr '\n' ' ' | cut -c1-200)"
}

for name in "${names[@]}"; do
  run "$name" &
  while [ "$(jobs -rp | wc -l)" -ge "${SAMPLE_JOBS:-4}" ]; do sleep 0.1; done
done
wait
