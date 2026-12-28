"""Checks pictures of two samples against the formulas in the samples, where Mullion's pictures cannot be the measure.

Usage: check_formula.py residency PICTURE           every texture has the colour that the sample gives it
       check_formula.py hdr PICTURE FLOAT_PICTURE   the picture with 10 bits shows the same light as the one with floats
Prints one line and ends with 0 when the picture is right. Used by scripts/run-samples.sh.
"""
import colorsys
import struct
import sys

WIDTH, HEIGHT = 1280, 720


def load(path: str, wanted_format: int, size: int) -> bytes:
    with open(path, "rb") as file:
        words = file.readline().split()
        if words[:4] != [b"PICTURE", b"%d" % WIDTH, b"%d" % HEIGHT, b"%d" % wanted_format]:
            sys.exit("not the picture that was expected")
        pixels = file.read()
    if int(words[4]) != WIDTH * size or len(pixels) != WIDTH * size * HEIGHT:
        sys.exit("the picture has another size than its first line says")
    return pixels


def residency(path: str) -> None:
    """The sample draws as many textures as fit into memory at once, each one as a small strip at its own place."""
    pixels = load(path, 28, 4)
    background, count, per_row, height = bytes((0, 51, 102)), 8192, WIDTH // 2, 55
    drawn, wrong = [], 0
    for index in range(count):
        color = colorsys.hsv_to_rgb(index / per_row % 1, 0.75, 0.85)
        want = [int(c * 255) for c in color]
        left, top = index % per_row * 2, index // per_row * height
        found = {pixels[at * 4 : at * 4 + 3] for y in range(top, top + height) for at in (y * WIDTH + left, y * WIDTH + left + 1)}
        if found == {background}:
            continue
        drawn.append(index)
        wrong += len(found) != 1 or any(abs(a - b) > 1 for a, b in zip(found.pop(), want))
    print(f"{len(drawn)} textures drawn, {wrong} of them wrong")
    # They are neighbours, and 600 MB hold more than 500 of them.
    sys.exit(wrong > 0 or len(drawn) < 500 or drawn[-1] - drawn[0] != len(drawn) - 1)


def hdr(path: str, float_path: str) -> None:
    """Our engine does not say that it can show HDR, so the sample uses the curve of ordinary displays, sRGB."""
    ten, floats = load(path, 24, 4), load(float_path, 10, 8)
    worst, checked = 0.0, 0
    for y in range(0, HEIGHT, 3):
        for x in range(0, WIDTH, 3):
            word = struct.unpack_from("<I", ten, (y * WIDTH + x) * 4)[0]
            for i, light in enumerate(struct.unpack_from("<3e", floats, (y * WIDTH + x) * 8)):
                light = min(max(light, 0.0), 1.0)
                want = light * 12.92 if light <= 0.0031308 else 1.055 * light ** (1 / 2.4) - 0.055
                worst = max(worst, abs((word >> i * 10 & 1023) / 1023 - want))
                checked += light > 0
    print(f"by its own formula: off by at most {worst * 255:.2f} of 255")
    sys.exit(worst > 1 / 255 or checked < 10000)


if __name__ == "__main__":
    try:
        {"residency": residency, "hdr": hdr}[sys.argv[1]](*sys.argv[2:])
    except (OSError, KeyError, IndexError, TypeError) as problem:
        sys.exit(f"cannot check: {problem}")
