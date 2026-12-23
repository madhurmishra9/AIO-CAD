#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""CI only: reads the enclosure's STL and STEP (part_flow_test.dart, AIOCAD_SAVE_PART_TO) back.

The STL is read here: its triangles must close up. The STEP is read by gmsh, which has its own
geometry kernel build: it must hold one solid. Both must have the volume in volume.txt, which the
test works out by hand, and the size 120 x 80 x 40 mm.
Usage: check_part_exports.py DIR   (needs gmsh; run Python with -I)
"""
import collections
import pathlib
import struct
import sys

import gmsh

SIZE = (120, 80, 40)


def stl(path):
    data = path.read_bytes()
    (n,) = struct.unpack_from("<I", data, 80)
    assert len(data) == 84 + 50 * n, "wrong length"
    edges, volume, points = collections.Counter(), 0.0, []
    for i in range(n):
        v = struct.unpack_from("<9f", data, 84 + 50 * i + 12)
        a, b, c = v[:3], v[3:6], v[6:]
        points += (a, b, c)
        volume += (a[0] * (b[1] * c[2] - b[2] * c[1]) + a[1] * (b[2] * c[0] - b[0] * c[2])
                   + a[2] * (b[0] * c[1] - b[1] * c[0])) / 6
        edges.update([(a, b), (b, c), (c, a)])
    gaps = sum(1 for (a, b), k in edges.items() if k != 1 or edges[(b, a)] != 1)
    assert gaps == 0, f"{gaps} edges without exactly one neighbour"
    return volume, [max(p[k] for p in points) - min(p[k] for p in points) for k in range(3)], f"{n} triangles, closed"


def step(path):
    gmsh.initialize()
    gmsh.option.setNumber("General.Terminal", 0)
    gmsh.option.setString("Geometry.OCCTargetUnit", "MM")
    solids = [t for d, t in gmsh.model.occ.importShapes(str(path)) if d == 3]
    gmsh.model.occ.synchronize()
    assert len(solids) == 1, f"{len(solids)} solids"
    volume = gmsh.model.occ.getMass(3, solids[0])
    box = gmsh.model.occ.getBoundingBox(3, solids[0])
    gmsh.finalize()
    return volume, [box[k + 3] - box[k] for k in range(3)], "one solid"


folder = pathlib.Path(sys.argv[1])
want = float((folder / "volume.txt").read_text())
bad = False
for name, read, slack in (("enclosure.stl", stl, 5e-3), ("enclosure.step", step, 1e-6)):
    try:
        volume, size, what = read(folder / name)
        assert abs(volume - want) <= slack * want, f"volume {volume}, not {want}"
        assert all(abs(a - b) < 1e-3 for a, b in zip(size, SIZE)), f"size {size}"
        print(f"{name}: {what}, {volume:.1f} mm3 (by hand {want:.1f}), {' x '.join(f'{x:.3f}' for x in size)} mm")
    except (AssertionError, OSError, struct.error) as e:
        print(f"{name}: {e}")
        bad = True
sys.exit(bad)
