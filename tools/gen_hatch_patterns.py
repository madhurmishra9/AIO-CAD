#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Convert LibreCAD's hatch pattern tiles into DXF-style pattern line families.

LibreCAD (librecad/support/patterns/*.dxf, GPL-2.0-or-later) draws each pattern as a tile of
LINE entities that is repeated over the hatch on a rectangular lattice (the tile's extents).
DXF HATCH, and AIO-CAD's renderer, describe a pattern as families of parallel dashed lines.
Every segment repeated over the lattice is exactly one such family when its direction is a
lattice direction; other directions are moved to the nearest lattice direction with small
indices (within a degree). Collinear fragments merge into one dash pattern.

Usage: tools/gen_hatch_patterns.py <LibreCAD checkout> > core/src/draw2d/hatch_patterns.inc
"""
import math
import os
import sys

# Output name -> LibreCAD file. ANSI37 is ANSI31 crossed with itself at 90 degrees.
PATTERNS = [
    ("ANSI31", "ansi31"), ("ANSI37", "ansi31+cross"), ("BRICK", "brick"), ("AR-B816", "ar-b816"),
    ("AR-BRSTD", "ar-brstd"), ("CONCRETE", "ar-conc"), ("EARTH", "earth"), ("SAND", "sand"),
    ("GRASS", "grass"), ("SQUARE", "square"), ("CROSS", "cross"), ("HEX", "hex"), ("HONEYCOMB", "honeycomb"),
    ("AR-PARQ1", "ar-parq1"), ("AR-HBONE", "ar-hbone"), ("DOLMIT", "dolmit"), ("CLAY", "clay"), ("ANGLE", "angle"),
    ("BOX", "box"),
]
EPS = 1e-6


def groups(path):
    lines = open(path, encoding="latin-1").read().replace("\r", "").split("\n")
    for i in range(0, len(lines) - 1, 2):
        yield lines[i].strip(), lines[i + 1].strip()


def read_tile(path):
    """Returns (width, height, segments) from a LibreCAD pattern DXF."""
    g = list(groups(path))
    ext, var, section, segs = {}, None, None, []
    i = 0
    while i < len(g):
        c, v = g[i]
        if c == "0" and v == "SECTION" and i + 1 < len(g):
            section = g[i + 1][1]
        if section == "HEADER" and c == "9":
            var = v
        elif section == "HEADER" and var in ("$EXTMIN", "$EXTMAX") and c in ("10", "20"):
            ext.setdefault(var, {})[c] = float(v)
        if section == "ENTITIES" and c == "0" and v == "LINE":
            p = {}
            j = i + 1
            while j < len(g) and g[j][0] != "0":
                if g[j][0] in ("10", "20", "11", "21"):
                    p[g[j][0]] = float(g[j][1])
                j += 1
            segs.append(((p["10"], p["20"]), (p["11"], p["21"])))
            i = j
            continue
        i += 1
    x0, y0 = ext["$EXTMIN"]["10"], ext["$EXTMIN"]["20"]
    w = round(ext["$EXTMAX"]["10"] - x0, 3)
    h = round(ext["$EXTMAX"]["20"] - y0, 3)
    segs = [((a[0] - x0, a[1] - y0), (b[0] - x0, b[1] - y0)) for a, b in segs]
    return w, h, segs


def lattice_direction(d, w, h, limit=40, tol_deg=1.0):
    """The shortest lattice vector (i*w, j*h) within tol_deg of direction d, as (i, j)."""
    best = None
    for i in range(-limit, limit + 1):
        for j in range(-limit, limit + 1):
            if i == 0 and j == 0:
                continue
            vx, vy = i * w, j * h
            n = math.hypot(vx, vy)
            if vx * d[0] + vy * d[1] <= 0:
                continue
            err = abs(math.degrees(math.atan2(vx * d[1] - vy * d[0], vx * d[0] + vy * d[1])))
            if err <= tol_deg and (best is None or n < best[0] - EPS):
                best = (n, i, j)
    return None if best is None else (best[1], best[2])


def families(w, h, segs):
    by_dir = {}
    for a, b in segs:
        dx, dy = b[0] - a[0], b[1] - a[1]
        length = math.hypot(dx, dy)
        if length < 1e-6:
            continue
        if dy < -EPS or (abs(dy) <= EPS and dx < 0):  # one orientation per direction
            a, b, dx, dy = b, a, -dx, -dy
        ij = lattice_direction((dx / length, dy / length), w, h)
        if ij is None:
            sys.exit(f"no lattice direction for segment {a} {b}")
        by_dir.setdefault(ij, []).append((a, length))
    out = []
    for (i, j), items in sorted(by_dir.items()):
        px, py = i * w, j * h
        period = math.hypot(px, py)
        d = (px / period, py / period)
        n = (-d[1], d[0])
        spacing = w * h / period
        # The offset: the lattice vector one line over (across = spacing), nearest along.
        off = None
        for a_ in range(-60, 61):
            for b_ in range(-60, 61):
                vx, vy = a_ * w, b_ * h
                across = vx * n[0] + vy * n[1]
                if abs(across - spacing) < 1e-6 * max(1, spacing):
                    # Reduce along the lines by whole periods: still a lattice vector.
                    along = vx * d[0] + vy * d[1]
                    m = math.floor(along / period + 0.5)
                    vx, vy, along = vx - m * px, vy - m * py, along - m * period
                    if off is None or abs(along) < abs(off[2]) - EPS:
                        off = (vx, vy, along)
        if off is None:
            sys.exit(f"no offset for direction {(i, j)}")
        ox, oy, _ = off
        # Group segments by line: across coordinate modulo the spacing.
        lines = {}
        for (sx, sy), length in items:
            across = sx * n[0] + sy * n[1]
            key = round((across % spacing) / spacing * 1e5) % 100000
            lines.setdefault(key, []).append(((sx, sy), length))
        fams = []
        for key, segs_ in sorted(lines.items()):
            (bx, by), _ = segs_[0]
            intervals = []
            for (sx, sy), length in segs_:
                rel_across = (sx - bx) * n[0] + (sy - by) * n[1]
                k = round(rel_across / spacing)
                qx, qy = sx - k * ox, sy - k * oy  # moved onto the base line
                u = ((qx - bx) * d[0] + (qy - by) * d[1]) % period
                intervals.append((u, u + length))
            # Merge, modulo the period.
            pieces = []
            for u0, u1 in intervals:
                if u1 > period + EPS:
                    pieces += [(u0, period), (0.0, u1 - period)]
                else:
                    pieces.append((u0, min(u1, period)))
            pieces.sort()
            merged = []
            for u0, u1 in pieces:
                if merged and u0 <= merged[-1][1] + 1e-4:
                    merged[-1] = (merged[-1][0], max(merged[-1][1], u1))
                else:
                    merged.append((u0, u1))
            if len(merged) > 1 and merged[0][0] <= 1e-4 and merged[-1][1] >= period - 1e-4:
                merged[0] = (merged[-1][0] - period, merged[0][1])
                merged.pop()
            covered = sum(u1 - u0 for u0, u1 in merged)
            start = merged[0][0]
            base = (bx + d[0] * start, by + d[1] * start)
            dashes = []
            if covered < period - 1e-3:
                for k, (u0, u1) in enumerate(merged):
                    nxt = merged[k + 1][0] if k + 1 < len(merged) else merged[0][0] + period
                    dashes += [u1 - u0, -(nxt - u1)]
            angle = math.degrees(math.atan2(d[1], d[0]))
            fams.append((angle, base, (ox, oy), dashes))
        # Evenly spaced continuous lines (ANSI31's) are one family with a finer offset.
        if len(fams) > 1 and all(not f[3] for f in fams):
            across = sorted((f[1][0] * n[0] + f[1][1] * n[1]) % spacing for f in fams)
            step = spacing / len(fams)
            if all(abs((a - across[0]) - k * step) < 1e-3 for k, a in enumerate(across)):
                fams = [(fams[0][0], fams[0][1], (n[0] * step, n[1] * step), [])]
        out += fams
    return out


def main():
    root = sys.argv[1]
    src = os.path.join(root, "librecad", "support", "patterns")
    print("// SPDX-License-Identifier: GPL-2.0-or-later")
    print("// Generated by tools/gen_hatch_patterns.py from LibreCAD's hatch patterns")
    print("// (librecad/support/patterns, GPL-2.0-or-later, used under GPL-3). Do not edit.")
    print("// Per pattern: name, tile size, then families: angle, base x, base y, offset x, offset y,")
    print("// dash count, dashes (pattern units; LibreCAD tiles are about 100 units).")
    for name, file in PATTERNS:
        cross = file.endswith("+cross")
        w, h, segs = read_tile(os.path.join(src, file.split("+")[0] + ".dxf"))
        fams = families(w, h, segs)
        if cross:  # the same lines turned 90 degrees about the tile centre
            rot = [((h - a[1], a[0]), (h - b[1], b[0])) for a, b in segs]  # (x, y) -> (h - y, x)
            fams += families(h, w, rot)
        nums = []
        for angle, base, off, dashes in fams:
            nums += [angle, base[0], base[1], off[0], off[1], len(dashes)] + dashes
        body = ", ".join(f"{x:.6g}" for x in nums)
        print(f'{{"{name}", {len(fams)}, {{{body}}}}},')


if __name__ == "__main__":
    main()
