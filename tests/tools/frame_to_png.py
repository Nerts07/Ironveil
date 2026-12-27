"""Turns a raw frame saved by MULLION_D3D12_DUMP_FRAMES into a PNG. Usage: frame_to_png.py IN.frame OUT.png"""
import sys

from PIL import Image

ORDERS = {28: "RGBA", 29: "RGBA", 87: "BGRA", 91: "BGRA"}  # DXGI_FORMAT numbers
with open(sys.argv[1], "rb") as file:
    header = file.readline().decode("ascii").split()
    if header[:2] != ["mullion", "frame"] or len(header) != 7:
        sys.exit("not a Mullion frame")
    _, width, height, kind, row = map(int, header[2:])
    if kind not in ORDERS:
        sys.exit(f"DXGI format {kind} is not supported here")
    data = file.read()
Image.frombuffer("RGBA", (width, height), data, "raw", ORDERS[kind], row, 1).convert("RGB").save(sys.argv[2])
print(f"{sys.argv[2]}: {width}x{height}")
