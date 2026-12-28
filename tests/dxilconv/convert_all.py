"""Converts every .dxbc file of some folders to DXIL, then to a Metal library with Apple's converter. Each file gets a process of
its own, so that a crash is one failure and not the end. Usage: convert_all.py OUT_FOLDER FOLDER...     (from the project folder)

Writes OUT_FOLDER/results.json and prints a table with the reasons.
"""
import collections
import concurrent.futures
import json
import os
import pathlib
import re
import struct
import subprocess
import sys

root = pathlib.Path(__file__).resolve().parents[2]
apple = root / "build/tools/metal-shaderconverter"
out = pathlib.Path(sys.argv[1])
kinds = {0: "pixel", 1: "vertex", 2: "geometry", 3: "hull", 4: "domain", 5: "compute"}


def kind(path):
    data = path.read_bytes()
    for i in range(struct.unpack_from("<I", data, 28)[0]):
        at = struct.unpack_from("<I", data, 32 + 4 * i)[0]
        if data[at : at + 4] in (b"SHEX", b"SHDR"):
            version = struct.unpack_from("<I", data, at + 8)[0]
            return kinds.get(version >> 16, "?"), f"{version >> 4 & 15}.{version & 15}"
    return "?", "?"


def run(command, **environment):
    try:
        done = subprocess.run([str(c) for c in command], capture_output=True, timeout=60, env={**os.environ, **environment})
    except subprocess.TimeoutExpired:
        return "took longer than a minute"
    text = (done.stdout + done.stderr).decode("utf-8", "replace").strip()
    if done.returncode < 0:
        return f"crashed with signal {-done.returncode}"
    return None if done.returncode == 0 else text or f"status {done.returncode}"


def convert(path, group):
    folder = out / group
    folder.mkdir(parents=True, exist_ok=True)
    name = re.sub(r"[^\w.-]", "_", path.stem)
    dxil, library = folder / f"{name}.dxil", folder / f"{name}.metallib"
    for old in (dxil, library):
        old.unlink(missing_ok=True)
    stage, model = kind(path)
    result = {"file": str(path), "group": group, "stage": stage, "model": model}
    result["dxilconv"] = run([root / "build/dxilconv/own/dxbc2dxil", path, dxil])
    if result["dxilconv"] is None:
        result["apple"] = run([apple / "bin/metal-shaderconverter", dxil, "-o", library], DYLD_LIBRARY_PATH=str(apple / "lib"))
        if result["apple"] is None and not library.exists():
            result["apple"] = "said it worked, but wrote nothing"
    return result


jobs = [(p, pathlib.Path(f).name) for f in sys.argv[2:] for p in sorted(pathlib.Path(f).rglob("*.dxbc"))]
with concurrent.futures.ThreadPoolExecutor(6) as pool:
    results = list(pool.map(lambda job: convert(*job), jobs))
(out / "results.json").write_text(json.dumps(results, indent=1))

table = collections.Counter()
for r in results:
    key = (r["group"], r["stage"], r["model"])
    table[key + ("all",)] += 1
    table[key + ("dxil",)] += r["dxilconv"] is None
    table[key + ("metal",)] += r["dxilconv"] is None and r["apple"] is None
print(f"{'':28}{'shaders':>8}{'to DXIL':>9}{'to Metal':>9}")
for key in sorted({k[:3] for k in table}):
    print(f"{' '.join(key):28}" + "".join(f"{table[key + (c,)]:>{w}}" for c, w in (("all", 8), ("dxil", 9), ("metal", 9))))
for step in ("dxilconv", "apple"):
    reasons = collections.defaultdict(list)
    for r in results:
        if r.get(step):
            reasons[re.sub(r"0x[0-9a-f]+|\d+", "N", r[step].splitlines()[0])[:150]].append(pathlib.Path(r["file"]).stem)
    for reason, names in sorted(reasons.items(), key=lambda x: -len(x[1])):
        print(f"{step}, {len(names)} times: {reason}\n    {' '.join(names[:8])}")
