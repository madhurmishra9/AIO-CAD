#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks that a screenshot shows the M0 cube: enough "part blue" pixels in the central region.

Usage: check_cube_png.py SCREEN.png [--min-fraction 0.05]
Exit 0 if the cube is visible, 1 if not, 2 on a bad file. Standard library only (CI has no Pillow).

The cube's base colour is (0.38, 0.55, 0.78) and the viewport background is a neutral light grey,
so a lit cube pixel has blue clearly above red, while background, text and page pixels don't.
"""
import struct
import sys
import zlib


def read_png(path):
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    pos, idat, width = 8, b"", None
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos:pos + 4])
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or ctype not in (2, 6) or interlace:
                raise ValueError(f"unsupported PNG (depth {depth}, colour type {ctype}, interlace {interlace})")
            bpp = 4 if ctype == 6 else 3
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    if width is None:
        raise ValueError("no IHDR")
    raw = zlib.decompress(idat)
    stride = width * bpp
    rows, prev = [], bytearray(stride)
    for y in range(height):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 0xFF
            elif f == 2:
                line[x] = (line[x] + b) & 0xFF
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 0xFF
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 0xFF
        rows.append(line)
        prev = line
    return width, height, bpp, rows


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 2
    min_fraction = 0.05
    if "--min-fraction" in args:
        i = args.index("--min-fraction")
        min_fraction = float(args[i + 1])
        del args[i:i + 2]
    try:
        w, h, bpp, rows = read_png(args[0])
    except (OSError, ValueError, zlib.error) as e:
        print(f"{args[0]}: {e}")
        return 2
    # Central 50% x 40% of the screen: inside the viewport on phone and desktop layouts alike.
    x0, x1, y0, y1 = int(w * 0.25), int(w * 0.75), int(h * 0.30), int(h * 0.70)
    total = blue = 0
    for y in range(y0, y1):
        row = rows[y]
        for x in range(x0, x1):
            r, g, b = row[x * bpp], row[x * bpp + 1], row[x * bpp + 2]
            total += 1
            if b - r > 25 and b > 80:
                blue += 1
    fraction = blue / max(1, total)
    ok = fraction >= min_fraction
    print(f"{args[0]}: {w}x{h}, part-blue pixels in centre {fraction:.1%} "
          f"(need {min_fraction:.0%}) -> {'cube visible' if ok else 'NO CUBE'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
