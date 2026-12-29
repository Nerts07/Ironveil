"""Where a frame's GPU time goes, from a record that Mullion writes with MULLION_DIAG=profile and MULLION_DIAG_PATH=<folder>.

usage: gpu_profile.py <file.diag> [first second] [last second]    seconds count from the first frame
       gpu_profile.py <file.diag> --seconds                       only one line for each second

The record has one line for each thing, with tabs between its parts. All times are in nanoseconds. Read here: `frame`,
`calibration` (how the GPU's clock runs beside the CPU's), `pass` (one encoder with its draws) and `target`.
"""
import collections
import sys

UNWRITTEN = {0, 2**64 - 1}


class Pass:
    def __init__(self, parts, scale):
        self.key, self.kind = tuple(parts[1:4]), parts[4]
        self.runs = [run.rsplit("*", 3) for run in parts[6].split("|") if run]
        stamps = list(map(int, parts[7:]))
        spans = [(a, b) for a, b in zip(stamps[::2], stamps[1::2]) if a not in UNWRITTEN and b not in UNWRITTEN and b > a]
        # The parts of a render pass can overlap, so take the time from its first beginning to its last end.
        self.ms = (max(b for _, b in spans) - min(a for a, _ in spans)) * scale / 1e6 if spans else 0.0
        self.stages = [(b - a) * scale / 1e6 for a, b in spans]
        self.draws = sum(int(run[1]) for run in self.runs)
        self.targets = ""


def read(path):
    """Frames as (seconds, passes). A pass belongs to the frame that is presented after its command buffer."""
    scale, frames, waiting, targets, first = {}, [], [], collections.defaultdict(list), None
    for line in open(path, errors="replace"):
        parts = line.rstrip("\n").split("\t")
        if parts[0] == "calibration" and len(parts) >= 7:
            cpu0, gpu0, cpu1, gpu1 = map(int, parts[3:7])
            if cpu1 > cpu0 and gpu1 > gpu0:
                scale[tuple(parts[1:3])] = (cpu1 - cpu0) / (gpu1 - gpu0)
        elif parts[0] == "pass" and len(parts) >= 7:
            waiting.append(parts)
        elif parts[0] == "target" and len(parts) >= 5:
            targets[tuple(parts[1:4])].append(parts[4:])
        elif parts[0] == "frame":
            now = int(parts[3])
            first = first if first is not None else now
            frames.append(((now - first) / 1e9, waiting))
            waiting = []
    result = []
    for seconds, lines in frames:
        passes = [Pass(parts, scale.get(tuple(parts[1:3]), 1.0)) for parts in lines]
        for one in passes:
            # binding, slot, texture, width, height, format, mip, slice
            one.targets = " ".join(f"{t[3]}x{t[4]}:{t[5]}" for t in targets.get(one.key, []) if len(t) >= 6)
        result.append((seconds, passes))
    return result


def table(title, rows, frames, top=14):
    total = sum(ms for ms, _ in rows.values()) or 1
    print(f"\n{title}")
    for name, (ms, count) in sorted(rows.items(), key=lambda row: -row[1][0])[:top]:
        print(f"  {ms / frames:8.2f} ms a frame {100 * ms / total:5.1f}%  {count / frames:7.1f} a frame  {name}")


def main():
    frames = read(sys.argv[1])
    if "--seconds" in sys.argv:
        seconds = collections.defaultdict(list)
        for when, passes in frames:
            seconds[int(when)].append(passes)
        for second, group in sorted(seconds.items()):
            n = len(group)
            print(f"{second:4d} s: {n:3d} frames, {sum(p.ms for g in group for p in g) / n:7.1f} ms GPU, "
                  f"{sum(map(len, group)) / n:6.1f} passes, {sum(p.draws for g in group for p in g) / n:7.0f} draws")
        return
    begin, end = (float(sys.argv[2]), float(sys.argv[3])) if len(sys.argv) > 3 else (0, 1e9)
    chosen = [passes for when, passes in frames if begin <= when <= end]
    n = len(chosen)
    if not n:
        sys.exit("no frames in this part")
    every = [one for passes in chosen for one in passes]
    print(f"{n} frames, {sum(p.ms for p in every) / n:.1f} ms of passes, {len(every) / n:.0f} passes and "
          f"{sum(p.draws for p in every) / n:.0f} draws a frame")
    rows = collections.defaultdict(lambda: [0.0, 0])
    for one in every:
        rows[one.kind][0] += one.ms
        rows[one.kind][1] += 1
    table("By kind", rows, n)
    rows = collections.defaultdict(lambda: [0.0, 0])
    for one in every:
        name = " + ".join(sorted({run[0] for run in one.runs})[:3]) or "no draws"
        more = len({run[0] for run in one.runs}) - 3
        rows[f"{one.kind} {one.targets} [{name}{f' and {more} more' if more > 0 else ''}]"][0] += one.ms
        rows[f"{one.kind} {one.targets} [{name}{f' and {more} more' if more > 0 else ''}]"][1] += 1
    table("By target and pipelines", rows, n)
    rows = collections.defaultdict(lambda: [0.0, 0])
    for one in every:
        rows[one.targets or one.kind + " without target"][0] += one.ms
        rows[one.targets or one.kind + " without target"][1] += 1
    table("By target", rows, n)


main()
