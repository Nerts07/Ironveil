"""Frame rate and GPU time from a log made with MTL_HUD_LOG_ENABLED=1. Usage: hud_stats.py LOG [seconds to skip]

Each line holds: first frame, two counters, memory, then a frame time and a GPU time in ms for every frame.
"""
import re
import sys

frames, gpu, memory = [], [], []
for line in open(sys.argv[1], errors="replace"):
    match = re.search(r"metal-HUD: ([\d.,]+)", line)
    if not match:
        continue
    values = [float(value) for value in match.group(1).rstrip(",").split(",")]
    pairs = values[3:]
    frames += pairs[0::2]
    gpu += pairs[1::2]
    memory.append(values[2])
skip, elapsed, start = float(sys.argv[2]) * 1000 if len(sys.argv) > 2 else 0, 0, 0
while start < len(frames) and elapsed < skip:
    elapsed += frames[start]
    start += 1
frames, gpu = frames[start:], sorted(gpu[start:])
if not frames:
    sys.exit("no frames in this log")
ordered = sorted(frames)
at = lambda values, share: values[min(len(values) - 1, int(len(values) * share))]
print(f"seconds={sum(frames) / 1000:.0f} frames={len(frames)} fps={1000 * len(frames) / sum(frames):.1f} "
      f"median={at(ordered, 0.5):.1f}ms p99={at(ordered, 0.99):.1f}ms p999={at(ordered, 0.999):.1f}ms "
      f"worst={ordered[-1]:.0f}ms slow={sum(time > 50 for time in frames)} "
      f"gpu={at(gpu, 0.5):.1f}ms memory={memory[0]:.0f}->{memory[-1]:.0f}MB")
