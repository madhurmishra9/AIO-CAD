#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks that a screenshot shows a drawing: line work in the central region of the screen.

Usage: check_drawing_png.py SCREEN.png [--min-fraction 0.003] [--min-columns 0.3]
Exit 0 if a drawing is visible, 1 if not, 2 on a bad file. Standard library only (CI has no
Pillow); the PNG reader is check_cube_png.py's.

The drawing area's background is its most common colour. An "ink" pixel differs from it by more
than 250 (sum over R, G, B): line work, not the lighter axes and grid. A drawing needs ink on at
least --min-fraction of the region's pixels, spread over at least --min-columns of its columns,
so a blank view, a frame drawn wrongly as one flat colour, or a stray label doesn't pass.
"""
import collections
import importlib.util
import os
import sys


def load_reader():
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "check_cube_png.py")
    spec = importlib.util.spec_from_file_location("check_cube_png", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.read_png


def main(argv):
    args = list(argv[1:])
    if not args:
        print(__doc__)
        return 2
    min_fraction, min_columns = 0.003, 0.3
    path = args.pop(0)
    while args:
        flag = args.pop(0)
        if flag == "--min-fraction":
            min_fraction = float(args.pop(0))
        elif flag == "--min-columns":
            min_columns = float(args.pop(0))
        else:
            print(f"unknown option {flag}")
            return 2
    try:
        width, height, bpp, raw = load_reader()(path)
    except (OSError, ValueError) as e:
        print(f"{path}: {e}")
        return 2
    x0, x1 = width // 4, width * 3 // 4
    y0, y1 = height * 3 // 10, height * 8 // 10
    region = [[tuple(raw[y][x * bpp:x * bpp + 3]) for x in range(x0, x1)] for y in range(y0, y1)]
    counts = collections.Counter(p for row in region for p in row)
    if not counts:
        print(f"{path}: empty image")
        return 2
    bg = counts.most_common(1)[0][0]
    ink, columns = 0, set()
    for row in region:
        for x, p in enumerate(row):
            if abs(p[0] - bg[0]) + abs(p[1] - bg[1]) + abs(p[2] - bg[2]) > 250:
                ink += 1
                columns.add(x)
    total = (x1 - x0) * (y1 - y0)
    fraction, spread = ink / total, len(columns) / (x1 - x0)
    ok = fraction >= min_fraction and spread >= min_columns
    print(f"{path}: {width}x{height}, background {bg}, ink {fraction:.4f} of the region "
          f"(need {min_fraction}), in {spread:.2f} of its columns (need {min_columns}): "
          f"{'drawing visible' if ok else 'NO DRAWING'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
