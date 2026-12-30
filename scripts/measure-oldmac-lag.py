#!/usr/bin/env python3
"""Measures how long the mouse takes to reach the screen in Half-Life for the Mac, with tests/tools/turn_probe.m.

usage: scripts/measure-oldmac-lag.py <name>[,full][,without][,VARIABLE=value or setting=value]...  ...
Every word is one run of about 12 seconds, one after another. `full` fills the screen, and `without` leaves out our library
against input lag. Words with capital letters are variables, all others are settings of the game. The runs of docs/STATUS.md:
  scripts/measure-oldmac-lag.py before,full,without after,full sync-off,full,gl_vsync=0
  LAG_SECONDS=16  measures for longer than 6.5 seconds     LAG_LIST=1  prints every value
It needs Half-Life from Steam for the Mac, and Steam has to be open. It plays a copy in build/oldmac-lag. Leave the Mac alone
while it runs, because the game needs to be in front.
"""
import glob, os, pathlib, re, statistics, subprocess, sys, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
WORK = ROOT / "build/oldmac-lag"
COPY = WORK / "hl"
GAME = COPY / "steamapps/common/Half-Life"
WAIT, TURNS = 3, float(os.environ.get("LAG_SECONDS", 6.5))  # seconds


def prepare():
    COPY.mkdir(parents=True, exist_ok=True)
    probe = ROOT / "tests/tools/turn_probe.m"
    subprocess.run(["xcrun", "clang", "-Os", "-Wall", "-Wextra", "-fobjc-arc", "-arch", "arm64", "-mmacosx-version-min=15.0", "-dynamiclib", "-install_name",
                    "turn_probe.dylib", probe, "-framework", "AppKit", "-framework", "Metal", "-framework", "QuartzCore", "-o", WORK / "turn_probe.dylib"], check=True)
    subprocess.run(["codesign", "--force", "--sign", "-", WORK / "turn_probe.dylib"], check=True, stderr=subprocess.DEVNULL)
    subprocess.run([ROOT / "scripts/build-less-lag.sh", WORK / "less_lag.dylib"], check=True)
    subprocess.run(["swift", "build", "--package-path", ROOT / "app", "--product", "ironveil-cli"], check=True, stdout=subprocess.DEVNULL,
                   env={"DEVELOPER_DIR": "/Applications/Xcode.app/Contents/Developer"} | os.environ)
    if GAME.exists():
        return
    steam = pathlib.Path.home() / "Library/Application Support/Steam/steamapps"
    if not (steam / "common/Half-Life/hl.sh").exists():
        sys.exit("Half-Life for the Mac is not installed in Steam.")
    GAME.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cp", "-Rc", steam / "common/Half-Life", GAME], check=True)  # takes almost no space
    subprocess.run(["cp", steam / "appmanifest_70.acf", COPY / "steamapps"], check=True)


def processor_time():
    """Seconds that the game has kept a core busy."""
    for line in subprocess.run(["ps", "-axo", "time=,command="], capture_output=True, text=True).stdout.splitlines():
        used, _, program = line.strip().partition(" ")
        if program.startswith(str(COPY / "home/games")):
            return sum(float(part) * 60 ** i for i, part in enumerate(reversed(used.split(":"))))
    return 0


def play(name, words):
    probe, config = WORK / f"{name}.probe", GAME / "valve/config.cfg"
    probe.unlink(missing_ok=True)
    original = config.read_bytes()
    text, variables = original.decode("latin-1"), {}
    for word in words:
        key, _, value = word.partition("=")
        if key in ("full", "without"):
            continue
        if key.isupper() or key.startswith(("S32_", "IRONVEIL_", "TURN_")):
            variables[key] = value
        elif re.search(rf"(?m)^{key} ", text):
            text = re.sub(rf"(?m)^{key} .*", f'{key} "{value}"', text)
        else:
            text = f'{key} "{value}"\n' + text
    libraries = [str(WORK / "turn_probe.dylib")]
    if "without" not in words:
        libraries.insert(0, str(WORK / "less_lag.dylib"))
        variables = {"IRONVEIL_LESS_LAG": "32silicon", "S32_EVENT_POLL_MS": "0"} | variables
    variables |= {"DYLD_INSERT_LIBRARIES": ":".join(libraries), "TURN_PROBE": str(probe), "TURN_PROBE_AFTER": str(WAIT), "S32_MUTE": "1"}
    environment = dict(os.environ, IRONVEIL_MANIFEST=str(ROOT / "runtime/manifest.json"), IRONVEIL_HOME=str(COPY / "home"))
    cli, script = str(ROOT / "app/.build/debug/ironveil-cli"), str(GAME / "hl.sh")
    size = ["-fullscreen"] if "full" in words else ["-windowed", "-w", "1024", "-h", "640"]
    command = [cli, "run"] + [w for k, v in variables.items() for w in ("--env", f"{k}={v}")] + [script, *size, "+map", "stalkyard"]
    try:
        config.write_text(text, "latin-1")
        with open(WORK / f"{name}.log", "wb") as log:
            game = subprocess.Popen(command, env=environment, stdout=log, stderr=log)
            began = time.monotonic()
            while game.poll() is None and time.monotonic() - began < 40:
                time.sleep(0.2)
                # The probe starts with the first picture. So the time that the level needs to load does not count.
                if probe.exists() and probe.stat().st_size and time.monotonic() - began > 3:
                    time.sleep(WAIT)
                    before, start = processor_time(), time.monotonic()
                    time.sleep(TURNS - 1)
                    print(f"{name:26} {100 * (processor_time() - before) / (time.monotonic() - start):.0f}% of a core while playing")
                    break
            subprocess.run([cli, "stop", script], env=environment)
            game.wait(15)
    finally:
        config.write_bytes(original)
    return probe


def judge(name, probe):
    turns, shown, changed, finished, asked = [], {}, {}, {}, {}
    for line in probe.read_text().splitlines():
        kind, number, *rest = line.split()
        values = [float(x) for x in rest]
        if kind == "E": turns.append(values[0])
        if kind == "D": asked[int(number)], shown[int(number)] = values[0:2], values[2]
        if kind == "P": finished[int(number)], changed[int(number)] = values
    lags, waits = [], []
    for sent, following in zip(turns, turns[1:]):
        hit = next((n for n in sorted(shown) if shown[n] and sent < shown[n] < following and changed.get(n, 0) > 6), None)
        if hit:
            lags.append(shown[hit] - sent)
            waits.append(shown[hit] - finished[hit])
    if "LAG_LIST" in os.environ:
        print(" ".join(f"{1000 * x:.0f}" for x in lags))
    first = turns[0] if turns else 0
    times = sorted(t for t in shown.values() if t > first)
    made = sum(1 for n in shown if asked[n][0] > first)
    if not lags and len(times) > 10:
        ready = [shown[n] - finished[n] for n in shown if shown[n] > first and n in finished]
        print(f"{name:26} finished to shown {1000 * statistics.median(ready):5.1f} ms, {(len(times) - 1) / (times[-1] - times[0]):5.1f} shown a second", flush=True)
        return
    if len(lags) < 5 or len(times) < 10:
        print(f"{name:26} no result: {len(turns)} turns, {len(lags)} seen, {len(times)} pictures")
        return
    lags = sorted(1000 * x for x in lags)
    rate = (len(times) - 1) / (times[-1] - times[0])
    late = sum(1 for a, b in zip(times, times[1:]) if b - a > 0.025)
    print(f"{name:26} lag {statistics.median(lags):5.1f} ms, 90% within {lags[int(len(lags) * 0.9)]:5.1f}, best {lags[0]:5.1f} | finished to shown "
          f"{1000 * statistics.median(waits):5.1f} ms | {rate:5.1f} shown a second, {made - len(times)} never shown, {late} late | {len(lags)} of {len(turns) - 1} turns seen", flush=True)


if len(sys.argv) < 2 or sys.argv[1].startswith("-"):
    sys.exit(__doc__)
prepare()
for run in sys.argv[1:]:
    label, *options = run.split(",")
    judge(label, play(label, options))
