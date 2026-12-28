"""Takes the DXBC shaders out of a Unity Windows build. Usage: unity_shaders.py OUT_FOLDER FILE...

Unity keeps the programs of a shader compressed with LZ4, in pieces whose sizes stand before them: for each graphics API the
offset, the compressed and the full length of each piece, then one block with all of them. This looks for exactly that. It is
only for testing with shaders that Microsoft's compiler made, which is what Unity uses.
"""
import hashlib
import pathlib
import struct
import sys

out = pathlib.Path(sys.argv[1])


def lz4(data, size):
    result, i = bytearray(), 0
    while i < len(data):
        token = data[i]
        i += 1
        length = token >> 4
        if length == 15:
            while True:
                more = data[i]
                i, length = i + 1, length + more
                if more != 255:
                    break
        result += data[i : i + length]
        i += length
        if i >= len(data):
            break
        back = data[i] | data[i + 1] << 8
        i += 2
        length = token & 15
        if length == 15:
            while True:
                more = data[i]
                i, length = i + 1, length + more
                if more != 255:
                    break
        if not back or back > len(result):
            raise ValueError
        for _ in range(length + 4):
            result.append(result[-back])
    if len(result) != size:
        raise ValueError
    return bytes(result)


def lists(data, at, count):
    """Reads `count` lists of numbers, each with its length first."""
    result = []
    if struct.unpack_from("<I", data, at)[0] != count:
        raise ValueError
    at += 4
    for _ in range(count):
        n = struct.unpack_from("<I", data, at)[0]
        if not 0 < n < 5000:
            raise ValueError
        result.append(struct.unpack_from(f"<{n}I", data, at + 4))
        at += 4 + 4 * n
    return result, at


found, blocks = {}, 0
for name in sys.argv[2:]:
    data = pathlib.Path(name).read_bytes()
    for at in range(0, len(data) - 64, 4):
        count = struct.unpack_from("<I", data, at)[0]
        if not 0 < count < 8 or any(p > 40 for p in struct.unpack_from(f"<{count}I", data, at + 4)):
            continue
        try:
            offsets, end = lists(data, at + 4 + 4 * count, count)
            packed, end = lists(data, end, count)
            full, end = lists(data, end, count)
            total = struct.unpack_from("<I", data, end)[0]
            if [len(o) for o in offsets] != [len(p) for p in packed] or max(o + p for a, b in zip(offsets, packed) for o, p in zip(a, b)) != total:
                continue
            for api, (a, b, c) in enumerate(zip(offsets, packed, full)):
                for o, p, f in zip(a, b, c):
                    piece = lz4(data[end + 4 + o : end + 4 + o + p], f)
                    blocks += 1
                    start = piece.find(b"DXBC")
                    while start >= 0:
                        if start + 28 <= len(piece):
                            size = struct.unpack_from("<I", piece, start + 24)[0]
                            if 32 < size <= len(piece) - start:
                                shader = piece[start : start + size]
                                found[hashlib.sha256(shader).hexdigest()[:12]] = shader
                        start = piece.find(b"DXBC", start + 4)
        except (ValueError, IndexError, struct.error):
            continue
for name, shader in found.items():
    (out / f"unity.{name}.dxbc").write_bytes(shader)
print(f"{len(found)} different shaders from {blocks} blocks")
