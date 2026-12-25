#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks what release_flow_test exported with readers that aren't ours: gmsh (OCCT) for IGES, trimesh
for glTF and OBJ, Python's XML parser for SVG. Usage: check_release_exports.py DIR"""

import io
import pathlib
import struct
import sys
import xml.etree.ElementTree as ET
import zipfile

import gmsh
import trimesh

VOLUME = 80 * 50 * 20 + 30 * 30 * 15  # mm³: the base and the block on it
SIZE = (80, 50, 35)


def close(a, b, tolerance=1e-3):
    assert abs(a - b) <= tolerance * max(1, abs(b)), f"{a} is not {b}"


def only(folder, extension):
    (path,) = folder.glob(f"*.{extension}")
    return path


folder = pathlib.Path(sys.argv[1])

gmsh.initialize()
gmsh.option.setNumber("General.Terminal", 0)
gmsh.model.occ.importShapes(str(only(folder, "igs")))
gmsh.model.occ.synchronize()
x0, y0, z0, x1, y1, z1 = gmsh.model.getBoundingBox(-1, -1)
for got, want in zip((x1 - x0, y1 - y0, z1 - z0), SIZE):
    close(got, want)
area = sum(gmsh.model.occ.getMass(*face) for face in gmsh.model.getEntities(2))
close(area, 2 * (80 * 50 + 80 * 20 + 50 * 20) + 2 * (30 * 30 + 30 * 15 + 30 * 15))
gmsh.finalize()
print("IGES: size and area right")

scene = trimesh.load(only(folder, "glb"), force="scene")
close(sum(m.volume for m in scene.dump()) * 1e9, VOLUME)  # it is in metres
for got, want in zip(sorted(scene.extents), sorted(SIZE)):
    close(got * 1000, want)
close(scene.bounds[1][1] * 1000, SIZE[2])  # glTF's up is y
assert {"Base", "Block"} <= set(scene.graph.nodes), scene.graph.nodes
print("glTF: size, volume, names right")

with zipfile.ZipFile(only(folder, "zip")) as z:
    names = z.namelist()
    (obj,) = [n for n in names if n.endswith(".obj")]
    (mtl,) = [n for n in names if n.endswith(".mtl")]
    text = z.read(obj).decode()
    assert f"mtllib {mtl}" in text and "Base" in text and "Block" in text
    mesh = trimesh.load(io.StringIO(text), file_type="obj", force="mesh", skip_materials=True)
    close(mesh.volume, VOLUME)
print("OBJ: volume right, its colours beside it")

svg = ET.parse(only(folder, "svg")).getroot()
assert svg.tag.endswith("}svg") and svg.get("width") == "420mm" and svg.get("viewBox") == "0 0 420 297"
assert len(svg.findall(".//{*}path")) > 5
print("SVG: an A3 page with lines")

png = only(folder, "png").read_bytes()
w, h = struct.unpack(">II", png[16:24])
close(w / h, 190 / 22, 0.02)  # the drawing of 900 × 60 at 1:5, and 5 mm around it
print(f"PNG: {w} × {h}")
