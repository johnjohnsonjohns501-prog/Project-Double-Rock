#!/usr/bin/env python3
"""Gives the panel of a banner made by bannertool the shape and size of its picture.

shape_banner.py <banner.bnr> <picture.shape> <bannertool>
bannertool always shows its 256x128 picture on a panel of 26x13 units, which the HOME
Menu shows about pixel for pixel. The .shape file (make_art.py) holds the width and height
the panel is to have on the screen, in pixels. Without that file nothing is changed.
"""
import pathlib
import struct
import subprocess
import sys
import tempfile

HEADER = 0x88
UNITS = 26.0 / 256.0  # of the panel, for a pixel
MIDDLE = -0.5  # its height; bannertool has -1, which leaves less room below


def unpack(d):
    if d[0] != 0x11:
        sys.exit("shape_banner.py: the banner's model is not LZ11")
    size, i, out = d[1] | d[2] << 8 | d[3] << 16, 4, bytearray()
    while len(out) < size:
        flags = d[i]
        i += 1
        for bit in range(7, -1, -1):
            if len(out) >= size:
                break
            if not flags >> bit & 1:
                out.append(d[i])
                i += 1
                continue
            kind = d[i] >> 4
            if kind == 0:
                length, back, i = ((d[i] & 15) << 4 | d[i + 1] >> 4) + 0x11, (d[i + 1] & 15) << 8 | d[i + 2], i + 3
            elif kind == 1:
                length = ((d[i] & 15) << 12 | d[i + 1] << 4 | d[i + 2] >> 4) + 0x111
                back, i = (d[i + 2] & 15) << 8 | d[i + 3], i + 4
            else:
                length, back, i = kind + 1, (d[i] & 15) << 8 | d[i + 1], i + 2
            for _ in range(length):
                out.append(out[-back - 1])
    return out


def main():
    banner, shape, tool = (pathlib.Path(p) for p in sys.argv[1:4])
    if not shape.is_file():
        return
    width, height = (float(v) for v in shape.read_text().split())
    data = banner.read_bytes()
    start, = struct.unpack_from("<I", data, 8)
    sound, = struct.unpack_from("<I", data, 0x84)
    if data[:4] != b"CBMD" or start != HEADER or not start < sound < len(data):
        sys.exit("shape_banner.py: not a banner of bannertool")
    model = unpack(data[start:sound])
    size = (width * UNITS, height * UNITS)
    # Four corners, 20 bytes each (place, then place in the picture), and the size of the box.
    known = {(-13.0, -7.5): (-1, -1), (13.0, -7.5): (1, -1), (-13.0, 5.5): (-1, 1), (13.0, 5.5): (1, 1)}
    corners = [at for at in range(0, 0x2000, 4)
               if {struct.unpack_from("<2f", model, at + 20 * i) for i in range(4)} == set(known)]
    box = [at for at in range(0, 0x1000, 4) if struct.unpack_from("<2f", model, at) == (26.0, 13.0)]
    if len(corners) != 1 or len(box) != 1:
        sys.exit("shape_banner.py: the banner's model is not the known one")
    for i in range(4):
        x, y = known[struct.unpack_from("<2f", model, corners[0] + 20 * i)]
        struct.pack_into("<2f", model, corners[0] + 20 * i, x * size[0] / 2, MIDDLE + y * size[1] / 2)
    struct.pack_into("<2f", model, box[0], *size)
    with tempfile.TemporaryDirectory() as folder:
        plain, packed = pathlib.Path(folder, "model"), pathlib.Path(folder, "packed")
        plain.write_bytes(model)
        subprocess.run([str(tool.resolve()), "lz11", "-i", str(plain), "-o", str(packed)], check=True, stdout=subprocess.DEVNULL)
        body = packed.read_bytes()
    if unpack(body) != model:
        sys.exit("shape_banner.py: packing the model failed")
    head = bytearray(data[:HEADER])
    body += bytes(-(HEADER + len(body)) % 16)
    struct.pack_into("<I", head, 0x84, HEADER + len(body))
    banner.write_bytes(bytes(head) + body + data[sound:])


main()
