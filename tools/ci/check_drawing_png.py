#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks that a screenshot shows a drawing: line work in the central region of the screen.

Usage: check_drawing_png.py SCREEN.png [--min-fraction 0.003] [--min-columns 0.3]
                            [--region X0,Y0,X1,Y1] [--shaded | --colour RRGGBB]
Exit 0 if a drawing is visible, 1 if not, 2 on a bad file. Standard library only (CI has no
Pillow); the PNG reader is check_cube_png.py's.

The drawing area's background is its most common colour. An "ink" pixel differs from it by more
than 250 (sum over R, G, B): line work, not the lighter axes and grid. A drawing needs ink on at
least --min-fraction of the region's pixels, spread over at least --min-columns of its columns,
so a blank view, a frame drawn wrongly as one flat colour, or a stray label doesn't pass.

--region gives the region as fractions of the screen (default 0.25,0.3,0.75,0.8). --shaded checks
for a 3D view instead: surfaces, every pixel that differs from the background by more than 60 (in
a light or a dark theme), which a 3D view covers much more of than line work does. With
--min-fraction 0.15 a plan's 2D drawing (about 0.1: thin lines, a little poché) fails, its 3D
preview (about 0.28) passes. --colour counts only pixels near one colour: how fully constrained
geometry is drawn, say.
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
    region_box, shaded, colour = (0.25, 0.3, 0.75, 0.8), False, None
    path = args.pop(0)
    while args:
        flag = args.pop(0)
        if flag == "--min-fraction":
            min_fraction = float(args.pop(0))
        elif flag == "--min-columns":
            min_columns = float(args.pop(0))
        elif flag == "--region":
            region_box = tuple(float(v) for v in args.pop(0).split(","))
        elif flag == "--shaded":
            shaded = True
        elif flag == "--colour":
            rgb = int(args.pop(0), 16)
            colour = (rgb >> 16, rgb >> 8 & 0xFF, rgb & 0xFF)
        else:
            print(f"unknown option {flag}")
            return 2
    try:
        width, height, bpp, raw = load_reader()(path)
    except (OSError, ValueError) as e:
        print(f"{path}: {e}")
        return 2
    x0, x1 = int(width * region_box[0]), int(width * region_box[2])
    y0, y1 = int(height * region_box[1]), int(height * region_box[3])
    region = [[tuple(raw[y][x * bpp:x * bpp + 3]) for x in range(x0, x1)] for y in range(y0, y1)]
    counts = collections.Counter(p for row in region for p in row)
    if not counts:
        print(f"{path}: empty image")
        return 2
    bg = counts.most_common(1)[0][0]
    ink, columns = 0, set()
    for row in region:
        for x, p in enumerate(row):
            if colour:
                hit = sum(abs(a - b) for a, b in zip(p, colour)) < 60
            else:
                hit = sum(abs(a - b) for a, b in zip(p, bg)) > (60 if shaded else 250)
            if hit:
                ink += 1
                columns.add(x)
    total = (x1 - x0) * (y1 - y0)
    fraction, spread = ink / total, len(columns) / (x1 - x0)
    ok = fraction >= min_fraction and spread >= min_columns
    print(f"{path}: {width}x{height}, background {bg}, ink {fraction:.4f} of the region "
          f"(need {min_fraction}), in {spread:.2f} of its columns (need {min_columns}): "
          f"{('3D view' if shaded else 'drawing') + ' visible' if ok else 'NO 3D VIEW' if shaded else 'NO DRAWING'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
