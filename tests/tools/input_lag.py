"""How long input took to reach the screen. Usage: input_lag.py LABEL SKIP GAME PROBE [SCREEN]

GAME is written by tests/windows/input_lag.cpp, PROBE by tests/tools/lag_probe.m and SCREEN by tests/tools/screen_watch.m.
SKIP is how many seconds at the start do not count.

  lag     from the moment a key was pressed until the first picture that knows of it was shown
  age     from the moment the game looked for input until that picture was shown. Every picture counts here
  late    pictures that stayed for longer than the usual time, of 1000

With LAG_LIMIT=40, it fails when the age is more than 40 ms, when there are fewer than 58 pictures a second, or when the
display never showed more than a few of them.

The first line takes the time when a picture was shown from Metal, the second one from the pixels of the screen.
"""
import bisect
import os
import sys


def step(value):
    """The number from 0 to 7 behind one colour, or None when it is not one of ours."""
    nearest = min(7, max(0, round((value - 16) / 32)))
    return nearest if abs(value - (nearest * 32 + 16)) <= 12 else None


def read_game(path):
    lines = open(path).read().split("\n")
    frequency = float(lines[0].split()[1])
    rows = (line.split() for line in lines[1:])
    return [(int(row[0]), int(row[1]), *(int(part) / frequency for part in row[2:])) for row in rows if len(row) == 6]


def read_probe(path):
    offset, events, drawables = 0.0, {}, {}
    for line in open(path):
        parts = line.split()
        if parts[:1] == ["CLOCK"]:
            offset = float(parts[2]) - float(parts[1])
        elif parts[:1] == ["E"] and len(parts) == 3:
            events[int(parts[1])] = float(parts[2]) + offset
        elif parts[:1] == ["D"] and len(parts) == 8:
            before, after, shown = map(float, parts[2:5])
            drawables[int(parts[1])] = (before + offset, after + offset, shown + offset if shown else None, *map(int, parts[5:8]))
    return events, drawables


def read_screen(path, pictures):
    """When each picture was first on the screen. The colours give its number up to 64, and the time gives the rest."""
    offset, seen = 0.0, {}
    presented = [picture[4] for picture in pictures]
    for line in open(path):
        parts = line.split()
        if parts[:1] == ["CLOCK"]:
            offset = float(parts[2]) - float(parts[1])
        elif parts[:1] == ["S"] and len(parts) == 5:
            time = float(parts[1]) + offset
            _, low, high = map(step, map(int, parts[2:5]))
            if low is None or high is None:
                continue
            index = bisect.bisect_right(presented, time) - 1
            while index >= 0 and pictures[index][0] & 63 != high * 8 + low:
                index -= 1
            if index >= 0 and time - presented[index] < 0.9:
                seen.setdefault(index, time)
    return seen


def at(values, share):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(len(ordered) * share))] if ordered else float("nan")


def ms(value):
    return f"{value * 1000:5.1f}"


def describe(label, pictures, times, events, begin, more=""):
    shown, ages, counts = [], [], []
    for index, picture in enumerate(pictures):
        if index in times and times[index] and picture[3] >= begin:
            shown.append(times[index])
            counts.append(picture[1])
            ages.append(times[index] - picture[3])
    if len(shown) < 20:
        return print(f"{label:<30} only {len(shown)} pictures were seen")
    lags = []
    for number, sent in events.items():
        first = bisect.bisect_left(counts, number)
        if sent >= begin and first < len(counts):
            lags.append(shown[first] - sent)
    steps = [b - a for a, b in zip(shown, shown[1:])]
    limit = float(os.environ.get("LAG_LIMIT", "inf"))
    fps = (len(shown) - 1) / (shown[-1] - shown[0])
    if at(ages, 0.5) * 1000 > limit or (limit < 1000 and fps < 58):
        print(f"FAIL {label}: age {ms(at(ages, 0.5))} ms, at most {limit:.0f} allowed, {fps:.1f} fps")
        global failed
        failed = True
    late = sum(1 for one in steps if one > at(steps, 0.5) * 1.5)
    print(f"{label:<30} lag {ms(at(lags, 0.5))} ms (90%: {ms(at(lags, 0.9))})   age {ms(at(ages, 0.5))} (90%: {ms(at(ages, 0.9))})   "
          f"{(len(shown) - 1) / (shown[-1] - shown[0]):5.1f} fps   late {1000 * late / len(steps):3.0f}   {more}keys {len(lags)}")


def main():
    label, skip = sys.argv[1], float(sys.argv[2])
    pictures = read_game(sys.argv[3])
    events, drawables = read_probe(sys.argv[4])
    if not pictures or not drawables:
        sys.exit(f"{label}: nothing was measured")
    begin = pictures[0][2] + skip

    # The n-th image that Metal hands out must be the n-th picture of the game. Its colour proves it.
    checked = wrong = 0
    for number, one in drawables.items():
        colours = [step(value) for value in one[3:6]]
        if one[3] >= 0 and number <= len(pictures):
            checked += 1
            wrong += colours != [pictures[number - 1][1] & 7, pictures[number - 1][0] & 7, pictures[number - 1][0] >> 3 & 7]
    if checked:
        print(f"{label}: {checked} pictures compared by their colour, {wrong} not the expected one")

    calls = [picture[5] - picture[4] for picture in pictures if picture[3] >= begin]
    waits = [one[1] - one[0] for one in drawables.values() if one[0] >= begin]
    lost = sum(1 for one in drawables.values() if one[0] >= begin and not one[2])
    describe(label, pictures, {number - 1: one[2] for number, one in drawables.items()}, events, begin,
             f"Present {ms(at(calls, 0.5))}   nextDrawable {ms(at(waits, 0.5))}   never shown {lost}   ")
    if "LAG_LIMIT" in os.environ and lost > 5:
        print(f"FAIL {label}: {lost} pictures were never shown")
        global failed
        failed = True
    if len(sys.argv) > 5:
        describe("  the same, on the screen", pictures, read_screen(sys.argv[5], pictures), events, begin)


failed = False
main()
sys.exit(failed)
