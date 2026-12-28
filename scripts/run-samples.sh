#!/bin/bash
# Runs Microsoft's Direct3D 12 samples, several at once, and saves some of their pictures.
# Usage: scripts/run-samples.sh mullion|engine [NAME=VALUE]... [sample]...    (default: all that are built)
#        scripts/run-samples.sh compare [sample]...
# Pictures and logs go to build/samples/out/<mullion or engine>. Prints one line for each sample. "compare" then says
# whether our engine's pictures are the same as those of Mullion, which has nothing to do with our code.
set -uo pipefail
cd "$(dirname "$0")/.."
engine="$1"; shift
[[ "$engine" =~ ^(mullion|engine|compare)$ ]] || { sed -n 3,4p "$0"; exit 2; }
settings=()
while [[ "${1:-}" == *=* ]]; do settings+=("$1"); shift; done
bin=build/samples/bin
out=build/samples/out/$engine
[ -d "$bin" ] || { echo "run scripts/build-samples.sh first" >&2; exit 2; }
if [ $# -gt 0 ]; then names=("$@"); else names=(); for exe in "$bin"/*/*.exe; do names+=("$(basename "$exe" .exe)"); done; fi

if [ "$engine" = compare ]; then
  tool=build/samples/obj/compare_pictures
  [ "$tool" -nt tests/samples/compare_pictures.cpp ] || clang++ -std=c++20 -O2 -Wall -Wextra tests/samples/compare_pictures.cpp -o "$tool" || exit 1
  bad=0
  for name in "${names[@]}"; do
    for picture in build/samples/out/mullion/"$name"-*.raw; do
      file=$(basename "$picture")
      if line=$("$tool" "$picture" "build/samples/out/engine/$file"); then word=same
      # It calculates on a thread of its own as fast as it can, so no two runs are the same, on any engine.
      elif [ "$name" = D3D12nBodyGravity ] && [ -f "build/samples/out/engine/$file" ]; then word=look
      else word=DIFFERS; bad=1; fi
      printf '%-7s %-34s %s\n' "$word" "${file%.raw}" "$line"
    done
  done
  exit $bad
fi

mkdir -p "$out"
export IRONVEIL_MANIFEST="$PWD/runtime/manifest.json"
real="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"

# Pictures to save, and keys that show the other modes of a sample: "20:0x31" presses the 1 before picture 20.
modes() { # <sample>
  case "$1" in
  D3D12Fullscreen) echo "3,60,90,150 20:0x20,75:0x27,110:0x20" ;;                 # full screen, another resolution, back
  D3D12HDR) echo "3,40,90 20:0x22,60:0x22" ;;                                     # 8, 10 and 16 bits
  D3D12ExecuteIndirect) echo "3,60,120 30:0x20,90:0x20" ;;                        # without and with culling
  D3D12SmallResources) echo "3,60,120 30:0x20,90:0x20" ;;                         # committed and placed textures
  D3D12SM6WaveIntrinsics) echo "5,15,25,35,45,55,65,75,85 10:0x32,20:0x33,30:0x34,40:0x35,50:0x36,60:0x37,70:0x38,80:0x39" ;;  # nine ways
  D3D12PipelineStateCache) echo "3,35,85,150 20:0x43,40:0x4d,60:0x43,90:0x31,95:0x32" ;;  # a new library, then single cached pipelines, then fewer effects
  D3D12Residency) echo "3,40,80 -" ;;                                             # it goes on to 8 GB, so stop early
  *) echo "3,60,150 -" ;;
  esac
}

run() { # <sample>
  local name="$1" log="$out/$1.log" status started=$SECONDS home="$PWD/build/samples/home/$1" prefix
  [ "$engine" = engine ] && home="$PWD/build/engine-test/$1/home"
  local frames keys
  read -r frames keys <<<"$(modes "$name")"
  local environment=("SAMPLE_OUT=G:\\${out//\//\\}\\$name" "SAMPLE_FRAMES=${SAMPLE_FRAMES:-$frames}")
  [ "$keys" = - ] || environment+=("SAMPLE_KEYS=$keys")
  [ "$name" = D3D12Residency ] && environment+=("IRONVEIL_BUDGET=600")  # MB, so that it must move textures away early
  environment+=(${settings[@]+"${settings[@]}"})  # what the caller wants comes last and wins
  rm -f "$out/$name"-*.raw "$log"
  if [ "$engine" = engine ]; then
    ENGINE_FOLDER="$name" scripts/run-on-engine.sh IRONVEIL_LOG=info "${environment[@]}" "$bin/$name/$name.exe" >"$log" 2>&1 & 
  else
    export IRONVEIL_HOME="$home"
    mkdir -p "$home"
    ln -sfn "$real/runtimes" "$IRONVEIL_HOME/runtimes"
    ln -sfn "$real/templates" "$IRONVEIL_HOME/templates"
    local extra=()
    for setting in "${environment[@]}"; do extra+=(--env "$setting"); done
    app/.build/debug/ironveil-cli run --env WINEDEBUG=+loaddll "${extra[@]}" --share "$PWD" "$bin/$name/$name.exe" >"$log" 2>&1 &
  fi
  local job=$!
  local late=
  while kill -0 $job 2>/dev/null; do
    if [ $((SECONDS - started)) -ge "${SAMPLE_SECONDS:-30}" ]; then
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
    "$late$(grep -aE 'terminate called|what\(\)|CAPTURE FAILED|PRESENT FAILED|crashed' "$log" | tr -d '\r' | sort -u | tr '\n' ' ' | cut -c1-200)"
}

for name in "${names[@]}"; do
  run "$name" &
  while [ "$(jobs -rp | wc -l)" -ge "${SAMPLE_JOBS:-4}" ]; do sleep 0.1; done
done
wait
