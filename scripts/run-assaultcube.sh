#!/bin/bash
# Plays AssaultCube 1.2.0.2, a 32-bit Mac game, with 32Silicon: a match against six bots, with keys and mouse from a script.
# Offline and silent. Needs build/mac32/app/32Silicon.app and build/mac32/assaultcube/game/AssaultCube.app, see docs/STATUS.md.
# Usage: scripts/run-assaultcube.sh [seconds]    (default 45, milestone B2 used 610)
set -euo pipefail
cd "$(dirname "$0")/.."
seconds="${1:-45}"
runtime="$PWD/build/mac32/app/32Silicon.app/Contents/Resources/Runtime/32silicon"
data="$PWD/build/mac32/assaultcube/game/AssaultCube.app/Contents/gamedata"
work="$PWD/build/mac32/assaultcube/run"
rm -rf "$work"
mkdir -p "$work/home/ac/config" "$work/pictures"
# The last word keeps the command alive while the game loads its first map.
cat >"$work/home/ac/config/autoexec.cfg" <<'CFG'
sleep 3000 [ closemenu; name Tester; soundvol 0; menuBotGameLength = 15; tmp_mode = 8; tmp_numbots = 6; tmp_botskill = medium; tmp_botmap = ac_desert; startbotmap ] 1
CFG
# Walks, turns, shoots, reloads and jumps, the same at every run.
input="$(/usr/bin/python3 -I - "$seconds" <<'PY'
import sys
words, time, step, x = [], 6.0, 0, 512
while time < int(sys.argv[1]) - 2:
    words.append(f"{time:.2f}:hold:13,2.6")  # W
    for part in range(8):
        x += 45 if step // 2 % 2 == 0 else -60
        words.append(f"{time + 0.2 + part * 0.12:.2f}:move:{200 + x % 600},{330 + part % 3 * 4}")
    for shot in range(4):
        words.append(f"{time + 1.4 + shot * 0.3:.2f}:down:{200 + x % 600},330")
        words.append(f"{time + 1.5 + shot * 0.3:.2f}:up:{200 + x % 600},330")
    if step % 3 == 0: words.append(f"{time + 2.7:.2f}:key:15")  # R
    if step % 4 == 1: words.append(f"{time + 1.0:.2f}:key:49")  # space
    time, step = time + 3, step + 1
print(";".join(words))
PY
)"
cd "$data"
env HOME="$work/home" S32_NO_NETWORK=1 S32_MUTE=1 S32_PRESENT_STATS=1 S32_RECORD="$work/record.json" \
  S32_WINDOW_SHOT="$work/pictures/match" S32_WINDOW_SHOT_EVERY=$((seconds > 100 ? 60 : 10)) S32_INPUT_SCRIPT="$input" \
  "$runtime" "$data/assaultcube.app" --home="$work/home/ac" --init -w1024 -h640 -t0 -v1 >"$work/game.log" 2>&1 & game=$!
trap 'kill "$game" 2>/dev/null || true' EXIT
for ((passed = 0; passed < seconds; passed += 5)); do
  sleep 5
  kill -0 "$game" 2>/dev/null || { echo "FAIL the game ended after about $passed seconds, see $work/game.log"; exit 1; }
done
kill "$game"
wait "$game" || true
/usr/bin/python3 -I - "$work" <<'PY'
import json, re, sys
work = sys.argv[1]
log = open(f"{work}/game.log", errors="replace").read()
record = json.load(open(f"{work}/record.json"))
rates = [float(rate) for rate in re.findall(r"present fps=([\d.]+)", log)][12:]  # after the match has loaded
hidden = [rate for rate in rates if rate > 70]
seen = [rate for rate in rates if rate <= 70]
print(f"{record['duration']:.0f} seconds, {record['cpu'] / record['duration'] * 100:.0f}% of a core, "
      f"{record['peak_footprint_mb']:.0f} MB at most")
if seen: print(f"window visible: {sum(seen) / len(seen):.1f} fps, slowest second {min(seen):.1f}")
if hidden: print(f"window hidden: {sum(hidden) / len(hidden):.1f} fps for {len(hidden)} seconds, which macOS allows")
bots = len(re.findall("^Bot connected", log, re.M))
good = bots >= 6 and not record["crash"] and not record["fatal"] and rates
print(f"{'PASS' if good else 'FAIL'} {bots} bots joined, crash: {record['crash'] or 'none'}, "
      f"missing functions: {record['missing'] or 'none'}")
sys.exit(not good)
PY
