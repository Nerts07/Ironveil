"""Starts Windows test programs many times and counts crashes, hangs and wrong pictures.

32-bit programs could fail at random on Apple silicon, because Rosetta may run 64-bit code of Wine as 32-bit code.
One start therefore proves nothing. Ends with 1 when more than one start in 40 fails. See docs/DECISIONS.md, 46 and 61.

usage: many_starts.py <wine folder> <work folder> <programs folder> <starts> <together> <name>=<program>[,VARIABLE=value]...
Every name needs a prefix in <work folder>/<name>/prefix, whose G: is the programs folder.
"""
import concurrent.futures
import os
import pathlib
import re
import subprocess
import sys
import time

LIMIT = 12  # seconds. A good start takes about two.


def base_environment(prefix, extra):
    """The same variables that the app gives a game."""
    environment = {key: os.environ[key] for key in ("HOME", "USER", "LOGNAME", "TMPDIR") if key in os.environ}
    environment |= {"PATH": "/usr/bin:/bin:/usr/sbin:/sbin", "LANG": "en_US.UTF-8", "WINEPREFIX": str(prefix),
                    "WINEDEBUG": "-all", "MVK_CONFIG_LOG_LEVEL": "1", "ROSETTA_ADVERTISE_AVX": "1"}
    # The library that Ironveil gives every Windows game, see tools/keep_mode.cpp.
    if library := os.environ.get("KEEP_MODE_LIBRARY"):
        environment["DYLD_INSERT_LIBRARIES"] = library
    return environment | extra


def judge(status, text):
    crash = re.search(r"Unhandled .*? at address ([0-9A-Fa-f]+)", text)
    if crash:
        return "crash", crash.group(0)
    if status is None:
        return "hang", (text.strip().splitlines() or ["no output"])[-1]
    if "FAIL" in text:
        return "wrong", next(line for line in text.splitlines() if "FAIL" in line)
    if status != 0 or "DONE" not in text or "PASS" not in text:
        return "crash", f"status {status}"
    return "good", ""


def series(wine, work, programs, starts, name, program, extra):
    folder = work / name
    environment = base_environment(folder / "prefix", extra)
    server = lambda option: subprocess.run([wine / "bin/wineserver", option], env=environment,
                                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    counts = {"good": 0, "crash": 0, "hang": 0, "wrong": 0}
    details = []
    log = folder / "start.log"
    server("-p")  # stays between the starts, which saves two seconds each time
    try:
        for start in range(starts):
            with open(log, "wb") as output:
                process = subprocess.Popen([wine / "bin/wine", "G:\\" + program, "--seconds", "0.3"], env=environment,
                                           cwd=programs, stdin=subprocess.DEVNULL, stdout=output, stderr=output)
                deadline = time.monotonic() + LIMIT
                crashed = False
                while process.poll() is None and time.monotonic() < deadline and not crashed:
                    time.sleep(0.05)
                    # Wine's debugger keeps a crashed program alive, so do not wait for its end.
                    crashed = b"Unhandled" in log.read_bytes()
            result, detail = judge(process.poll(), log.read_text(errors="replace"))
            counts[result] += 1
            if result != "good":
                details.append(f"start {start + 1}: {result}: {detail}")
                (folder / f"failed-{start + 1}.log").write_bytes(log.read_bytes())
            if process.poll() is None:
                server("-k")  # ends every program in this prefix, and in no other
                process.wait(LIMIT)
                server("-p")
    finally:
        server("-k")
    return name, counts, details


def main():
    wine, work, programs = (pathlib.Path(path).resolve() for path in sys.argv[1:4])
    starts, together = int(sys.argv[4]), int(sys.argv[5])
    jobs = []
    for word in sys.argv[6:]:
        name, _, rest = word.partition("=")
        program, *extra = rest.split(",")
        jobs.append((name, program, dict(item.split("=", 1) for item in extra)))
    failed = False
    with concurrent.futures.ThreadPoolExecutor(together) as pool:
        waiting = [pool.submit(series, wine, work, programs, starts, *job) for job in jobs]
        for job in waiting:
            name, counts, details = job.result()
            print(f"{name}: {counts['good']} of {sum(counts.values())} good, {counts['crash']} crashed, "
                  f"{counts['hang']} hung, {counts['wrong']} wrong", flush=True)
            for detail in details:
                print(f"    {detail}")
            failed |= len(details) > starts / 40
    return failed


sys.exit(main())
