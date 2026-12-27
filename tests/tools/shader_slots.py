"""Lists the inputs and outputs of compiled Direct3D shaders (DXBC or DXIL). Usage: shader_slots.py FILE..."""
import struct
import sys

for path in sys.argv[1:]:
    data = open(path, "rb").read()
    if data[:4] != b"DXBC":
        sys.exit(f"{path} is not a compiled Direct3D shader")
    count = struct.unpack_from("<I", data, 28)[0]
    print(path)
    for offset in struct.unpack_from(f"<{count}I", data, 32):
        tag, size = data[offset:offset + 4].decode("ascii"), struct.unpack_from("<I", data, offset + 4)[0]
        if tag == "DXIL":
            version = struct.unpack_from("<I", data, offset + 8)[0]
            print(f"  DXIL, shader model {version >> 4 & 15}.{version & 15}")
        if tag not in ("ISG1", "OSG1", "ISGN", "OSGN"):
            continue
        body = data[offset + 8:offset + 8 + size]
        for index in range(struct.unpack_from("<I", body)[0]):
            # The newer kind of list has a stream number before each entry and a precision after it.
            entry = 8 + index * 32 + 4 if tag.endswith("1") else 8 + index * 24
            name, number, _, _, slot, mask = struct.unpack_from("<IIIIIB", body, entry)
            text = body[name:body.index(b"\0", name)].decode("ascii")
            parts = "".join(c for bit, c in enumerate("xyzw") if mask >> bit & 1)
            print(f"  {'in ' if tag.startswith('I') else 'out'} slot {slot}  {text}{number}.{parts}")
