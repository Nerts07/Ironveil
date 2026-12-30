#!/usr/bin/env python3
"""Compares Half-Life for Windows with Rosetta (`today`) and with Wine for ARM64 (`arm64`), step R2 in docs/STATUS.md.

usage: scripts/measure-half-life.py today|arm64 <name>[,full][,setting=value][,VARIABLE=value]...  ...
Every word after the first is one run of about 30 seconds. It says how long a key press takes to reach the screen, how fast
the game can draw (its own command `timerefresh`), and what it costs. Leave the Mac alone while it runs, because the game
needs to be in front. It plays copies of the player's Steam in build/arm64. SHOT=1 also keeps a picture of each run.
"""
import json, os, pathlib, re, shutil, signal, statistics, subprocess, sys, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
WORK, REAL = ROOT / "build/arm64", pathlib.Path.home() / "Library/Application Support/Ironveil"
KEYS = float(os.environ.get("KEYS", 8))  # seconds
READY = "ironveil measures"  # the game says this once it has read our settings
STEAM = "drive_c/Program Files (x86)/Steam"


def copy_of_today():
    """An exact copy of the player's Steam for today's runtime. It shares its data, so it takes almost no space."""
    home = WORK / "home-today"
    if (home / "library.json").exists():
        return home
    shutil.rmtree(home, ignore_errors=True)
    steam = next(game for game in json.loads((REAL / "library.json").read_text())["games"] if game["kind"] == "steam")
    folder = home / "games" / steam["id"]
    folder.mkdir(parents=True)
    for name in ("runtimes", "templates"):
        (home / name).symlink_to(REAL / name)
    subprocess.run(["cp", "-Rc", REAL / "games" / steam["id"] / "prefix", folder / "prefix"], check=True)
    for key in ("executable", "sharedFolder"):
        steam[key] = steam[key].replace("/Users/" + os.environ["USER"] + "/Library/Application%20Support/Ironveil/", home.as_uri()[7:] + "/")
    (home / "library.json").write_text(json.dumps({"version": 1, "games": [steam]}))
    return home


class Runtime:
    def __init__(self, name):
        self.name = name
        self.home = copy_of_today() if name == "today" else WORK / "home"
        folder = next((self.home / "games").iterdir())
        self.prefix = folder / "prefix"
        self.game = self.copy_of_game()
        self.variables = {key: os.environ[key] for key in ("HOME", "USER", "LOGNAME", "TMPDIR")} | {
            "PATH": "/usr/bin:/bin:/usr/sbin:/sbin", "LANG": "en_US.UTF-8", "WINEPREFIX": str(self.prefix), "WINEDEBUG": "-all"}
        if name == "today":
            manifest = ROOT / "runtime/manifest.json"
            self.wine = REAL / "runtimes" / json.loads(manifest.read_text())["id"] / "wine/bin/wine"
            # As the app does it, with the libraries that it has put there.
            self.variables |= {"ROSETTA_ADVERTISE_AVX": "1", "MVK_CONFIG_LOG_LEVEL": "1", "DYLD_INSERT_LIBRARIES":
                               ":".join(str(REAL / f"{library}.dylib") for library in ("keep_mode", "less_lag", "bundle_gl"))}
        else:
            manifest = self.home / "manifest.json"
            self.wine = WORK / "runtime/wine/bin/wine"
            self.variables |= {"WINE_COMPATDB": "exe=hl.exe;opengl=cgl", "WINEDLLPATH": str(self.home / "driver"), "IRONVEIL_LOG": "info",
                               "IRONVEIL_APP_NAME": "Steam", "IRONVEIL_APP_NAME_FOLDER": str(self.home / "names/wine-mach9-0.9.1-arm64")}
        self.cli = [ROOT / "app/.build/debug/ironveil-cli"]
        self.outer = dict(os.environ, IRONVEIL_HOME=str(self.home), IRONVEIL_MANIFEST=str(manifest),
                          IRONVEIL_STEAM_HELPER=str(WORK / "steam_webhelper.exe"), IRONVEIL_DRIVER=str(WORK / "driver"))
        for library in ("keep_mode", "less_lag", "bundle_gl", "app_name"):
            self.outer[f"IRONVEIL_{library.upper()}_LIBRARY"] = str(REAL / f"{library}.dylib")

    def copy_of_game(self):
        """The game itself, outside of Steam's folders. Steam copies the settings and saves of the installed one to its cloud as
        soon as it ends, and from there into the player's own Half-Life. This test changes both."""
        copy = self.prefix / "drive_c/measure/Half-Life"
        if not copy.exists():
            copy.parent.mkdir(exist_ok=True)
            subprocess.run(["cp", "-Rc", self.prefix / STEAM / "steamapps/common/Half-Life", copy], check=True)
            shutil.rmtree(copy / "valve/SAVE")
            (copy / "steam_appid.txt").write_text("70")
        return copy

    def start_steam(self):
        log = self.prefix / STEAM / "logs/connection_log.txt"
        begin = log.stat().st_size if log.exists() else 0
        self.steam = subprocess.Popen(self.cli + ["steam", "-silent"], env=self.outer, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(90):
            time.sleep(1)
            if log.exists() and log.stat().st_size > begin and "'OK'" in log.read_text(errors="replace")[-20000:]:
                return time.sleep(8)  # its windows
        sys.exit("Steam did not sign in")

    def stop_steam(self):
        subprocess.run(self.cli + ["stop", "steam"], env=self.outer, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.steam.wait(30)


def processes():
    rows = subprocess.run(["ps", "-axo", "pid=,time=,command="], capture_output=True, text=True).stdout.splitlines()
    for row in rows:
        if re.match(r"\s*\d+\s+\S+\s+C:.measure.Half-Life.hl\.exe", row):
            number, used, _ = row.split(None, 2)
            yield int(number), sum(float(part) * 60 ** i for i, part in enumerate(reversed(used.split(":"))))


def memory(number):
    text = subprocess.run(["footprint", str(number)], capture_output=True, text=True).stdout
    found = re.search(r"Footprint: ([\d.]+) (\w+)", text)
    return float(found[1]) * {"KB": 1 / 1024, "MB": 1, "GB": 1024}[found[2]] if found else 0


def play(runtime, name, words):
    if list(processes()):
        sys.exit("Half-Life is already running")
    config, console = runtime.game / "valve/config.cfg", runtime.game / "qconsole.log"
    out = {kind: WORK / f"half-life-{runtime.name}-{name}.{kind}" for kind in ("keys", "screen", "log", "png")}
    for file in (*out.values(), console):
        file.unlink(missing_ok=True)
    original = config.read_bytes()
    text, variables = original.decode("latin-1"), dict(runtime.variables) | {"SteamAppId": "70", "SteamGameId": "70"}
    settings = {"m_yaw": "0", "m_pitch": "0", "sv_cheats": "1"}  # a real mouse must not turn the view, and timerefresh is a cheat
    for word in words:
        key, _, value = word.partition("=")
        if key.isupper():
            variables[key] = value
        elif key != "full":
            settings[key] = value
    for key, value in settings.items():
        text = re.sub(rf"(?m)^{key} [^\r\n]*\r?\n", "", text) + f'\r\n{key} "{value}"\r\n'
    for key, command in (("k", "default_fov 130"), ("l", "default_fov 90"), ("o", "timerefresh")):
        text = re.sub(rf'(?mi)^bind "{key}" [^\r\n]*\r?\n', "", text) + f'\r\nbind "{key}" "{command}"\r\n'
    text += f'\r\necho "{READY}"\r\n'
    size = ["-full", "-w", "1440", "-h", "900"] if "full" in words else ["-windowed", "-w", "1024", "-h", "640"]
    (runtime.prefix / "dosdevices/s:").unlink(missing_ok=True)
    (runtime.prefix / "dosdevices/s:").symlink_to(ROOT / "build/windows-tests")
    try:
        config.write_bytes(text.encode("latin-1"))
        # The runs end by force. The game takes that for a crash, and would ask questions at its next start.
        for value, kind, data in (("CrashInitializingVideoMode", "REG_DWORD", "0"), ("EngineDLL", "REG_SZ", "hw.dll")):
            subprocess.run([runtime.wine, "reg", "add", r"HKCU\Software\Valve\Half-Life\Settings", "/v", value, "/t", kind, "/d", data, "/f"],
                           env=variables, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        with open(out["log"], "wb") as log:
            options = dict(env=variables, stdin=subprocess.DEVNULL, stdout=log, stderr=log)
            game = subprocess.Popen([runtime.wine, r"C:\measure\Half-Life\hl.exe", "-steam", "-gl",
                                     "-novid", "-condebug", *size, "+map", "stalkyard"], cwd=runtime.game, **options)
            began = time.monotonic()
            while time.monotonic() - began < 40 and not (console.exists() and "stalkyard_load.cfg" in console.read_text(errors="replace")):
                time.sleep(0.2)
            loaded = time.monotonic() - began
            # With the player's own keys, this test would load and save games.
            if not console.exists() or READY not in console.read_text(errors="replace"):
                for number, _ in processes():
                    os.kill(number, signal.SIGKILL)
                print(f"{runtime.name} {name}: the game did not take our settings, so nothing was pressed, see {out['log']}", flush=True)
                return
            time.sleep(4)
            place = ("330", "560") if "full" in words else place_of_window()
            screen = subprocess.Popen([ROOT / "build/lag/screen_watch", out["screen"], *place, str(KEYS + 5)], stderr=log)
            keys = subprocess.Popen([runtime.wine, r"S:\game_keys.exe", "Half-Life", str(KEYS), "O", r"C:\game_keys.txt"], **options)
            time.sleep(3)
            mine = [number for number, _ in processes()]
            before, start = sum(used for _, used in processes()), time.monotonic()
            time.sleep(KEYS - 3)
            load = 100 * (sum(used for _, used in processes()) - before) / (time.monotonic() - start)
            if "SHOT" in os.environ:
                subprocess.run(["screencapture", "-x", out["png"]])
            used = sum(memory(number) for number in mine)
            keys.wait(30)
            screen.wait(30)
            for number, _ in processes():
                os.kill(number, signal.SIGKILL)  # so that it does not write its settings
            game.wait(20)
    finally:
        config.write_bytes(original)
    written = runtime.prefix / "drive_c/game_keys.txt"
    shutil.move(written, out["keys"])
    speeds = re.findall(r"\(([\d.]+) fps\)", console.read_text(errors="replace"))
    judge(f"{runtime.name} {name}", out, f"draws {' and '.join(speeds) or '?'} fps | {load:3.0f}% of a core | {used:4.0f} MB | level after {loaded:.0f} s")


def place_of_window():
    """The same part of the picture as in full screen. The game puts its window in the middle of the main display."""
    size = subprocess.run(["osascript", "-l", "JavaScript", "-e", "ObjC.import('AppKit'); const f = $.NSScreen.screens.js[0].frame.size; f.width + ' ' + f.height"],
                          capture_output=True, text=True).stdout.split()
    width, height = map(float, size)
    return str(width / 2 - 0.27 * 512), str(height / 2 + 0.12 * 320)


def judge(name, out, more):
    presses, screens, offset, front = [], [], 0, "?"
    for line in out["screen"].read_text().splitlines():
        kind, *rest = line.split()
        if kind == "CLOCK":
            offset = float(rest[1]) - float(rest[0])  # the game's clock also counts while the Mac sleeps
        if kind == "S":
            screens.append((float(rest[0]) + offset, tuple(map(int, rest[1:]))))
    for line in out["keys"].read_text().splitlines():
        kind, *rest = line.split()
        if kind == "E":
            presses.append(float(rest[1]))
        if kind == "FRONT":
            front = rest[0]
    changes = [b[0] for a, b in zip(screens, screens[1:]) if sum(abs(x - y) for x, y in zip(a[1], b[1])) > 24]
    lags = sorted(1000 * hit for press, following in zip(presses, presses[1:])
                  for hit in [next((change - press for change in changes if press < change < following), None)] if hit)
    if len(lags) < 5:
        print(f"{name:22} no lag seen: {len(presses)} presses, {len(screens)} pictures, {len(changes)} changes, front {front} | {more}", flush=True)
        return
    print(f"{name:22} lag {statistics.median(lags):5.1f} ms, 90% within {lags[int(len(lags) * 0.9)]:5.1f}, best {lags[0]:5.1f}, "
          f"{len(lags)} of {len(presses) - 1} | {more}", flush=True)


if len(sys.argv) < 3 or sys.argv[1] not in ("today", "arm64"):
    sys.exit(__doc__)
runtime = Runtime(sys.argv[1])
if "RUNNING" not in os.environ:
    runtime.start_steam()
try:
    for run in sys.argv[2:]:
        label, *options = run.split(",")
        play(runtime, label, options)
finally:
    if "RUNNING" not in os.environ:
        runtime.stop_steam()
