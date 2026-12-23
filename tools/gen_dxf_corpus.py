#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Writes the DXF test corpus (tests/fixtures/dxf/) with ezdxf (pip install ezdxf==1.4.5).
# The files are committed: the core tests don't need Python. Rerun after changing this script.
#   python3 tools/gen_dxf_corpus.py tests/fixtures/dxf
import math
import sys
from pathlib import Path

import ezdxf
from ezdxf.enums import TextEntityAlignment


def layers(doc):
    doc.layers.add("Walls", color=1, linetype="DASHED", lineweight=50)
    doc.layers.add("Hidden", color=3).off()
    doc.layers.add("Frozen", color=4).freeze()
    doc.layers.add("Locked", color=5).lock()
    if doc.dxfversion >= "AC1018":
        doc.layers.add("TrueColour", true_color=ezdxf.rgb2int((10, 200, 30)))
    doc.linetypes.add("BORDERLINE", pattern=[1.5, 1.0, -0.5], description="Border __ __ .")


def common(doc, msp):
    msp.add_line((0, 0), (100, 50), dxfattribs={"layer": "Walls"})
    msp.add_line((0, 10), (100, 10), dxfattribs={"color": 2, "linetype": "HIDDEN", "lineweight": 35})
    msp.add_line((0, 20), (100, 20), dxfattribs={"linetype": "BORDERLINE"})
    msp.add_circle((50, 50), 20, dxfattribs={"layer": "Hidden"})
    msp.add_arc((0, 0), 30, 10, 80)
    msp.add_point((5, 5))
    msp.add_text("Left", dxfattribs={"height": 2.5}).set_placement((0, -10))
    msp.add_text("Centre", dxfattribs={"height": 3, "rotation": 30}).set_placement(
        (50, -10), align=TextEntityAlignment.MIDDLE_CENTER
    )
    msp.add_text("Diameter %%c10 %%d %%p", dxfattribs={"height": 2}).set_placement((0, -20))
    blk = doc.blocks.new("Door", base_point=(0, 0))
    blk.add_line((0, 0), (900, 0))
    blk.add_arc((0, 0), 900, 0, 90)
    blk.add_attdef("TAG", (0, -50), dxfattribs={"height": 50})
    ins = msp.add_blockref("Door", (200, 0), dxfattribs={"rotation": 90, "xscale": 0.5, "yscale": 0.5})
    ins.add_attrib("TAG", "D-01", (200, -25), dxfattribs={"height": 25})


def modern(doc, msp):
    msp.add_circle((10, 10), 5, dxfattribs={"true_color": ezdxf.rgb2int((0x11, 0x22, 0x33))})
    msp.add_ellipse((0, 100), major_axis=(40, 10), ratio=0.5)
    msp.add_ellipse((100, 100), major_axis=(0, 30), ratio=0.25, start_param=0.5, end_param=2.5)
    msp.add_spline_control_frame([(0, 200), (30, 240), (70, 160), (100, 200)])
    msp.add_spline([(0, 300), (30, 340), (70, 260), (100, 300)])  # fit points only
    msp.add_open_spline([(0, 400), (20, 450), (60, 380), (90, 420), (120, 400)], degree=3)
    msp.add_lwpolyline([(0, 500, 0, 0, 0.5), (100, 500), (100, 600, 0, 0, -1), (0, 600)], format="xyseb",
                       close=True)
    msp.add_lwpolyline([(0, 700), (50, 720), (100, 700)], dxfattribs={"const_width": 2})
    msp.add_polyline2d([(0, 800), (50, 850), (100, 800)])
    msp.add_mtext("First line\\PSecond {\\fArial|b1;bold} line", dxfattribs={"char_height": 4}).set_location(
        (200, 200), attachment_point=5
    )
    # Dimensions (rendered: ezdxf writes their *D blocks).
    msp.add_linear_dim(base=(0, -60), p1=(0, -40), p2=(100, -40)).render()
    msp.add_aligned_dim(p1=(0, -100), p2=(100, -150), distance=15).render()
    msp.add_linear_dim(base=(120, 0), p1=(110, 0), p2=(110, 80), angle=90).render()
    msp.add_radius_dim(center=(300, 0), radius=40, angle=45).render()
    msp.add_diameter_dim(center=(400, 0), radius=30, angle=30).render()
    msp.add_angular_dim_3p(base=(530, 30), center=(500, 0), p1=(560, 0), p2=(530, 50)).render()
    msp.add_angular_dim_2l(base=(650, 20), line1=((600, 0), (700, 0)), line2=((600, 0), (680, 60))).render()
    msp.add_ordinate_x_dim(feature_location=(800, 30), offset=(10, 20)).render()
    # Kept verbatim (not modelled in M2).
    hatch = msp.add_hatch(color=3)
    hatch.paths.add_polyline_path([(0, 1000), (100, 1000), (100, 1100), (0, 1100)], is_closed=True)
    hatch.set_xdata("MYAPP", [(1000, "kept"), (1040, 3.5)])
    # A pattern hatch with line and arc edges, and a circular hole.
    pat = msp.add_hatch(color=1)
    pat.set_pattern_fill("ANSI31", scale=10, angle=0)
    ep = pat.paths.add_edge_path(flags=1)
    ep.add_line((300, 1200), (400, 1200))
    ep.add_arc((400, 1250), radius=50, start_angle=270, end_angle=90, ccw=True)
    ep.add_line((400, 1300), (300, 1300))
    ep.add_line((300, 1300), (300, 1200))
    hole = pat.paths.add_edge_path(flags=0)
    hole.add_arc((340, 1250), radius=20, start_angle=0, end_angle=360)
    # A half disc whose arc edge runs clockwise (from 180 to 0 degrees).
    half = msp.add_hatch(color=2)
    ep = half.paths.add_edge_path(flags=1)
    ep.add_line((600, 1200), (500, 1200))
    ep.add_arc((550, 1200), radius=50, start_angle=0, end_angle=180, ccw=False)
    # Kept raw: a gradient, and a spline edge.
    grad = msp.add_hatch()
    grad.set_gradient((255, 0, 0), (0, 0, 255))
    grad.paths.add_polyline_path([(700, 1200), (800, 1200), (800, 1300)], is_closed=True)
    spl = msp.add_hatch(color=4)
    ep = spl.paths.add_edge_path(flags=1)
    ep.add_spline(fit_points=[(900, 1200), (950, 1260), (1000, 1200)])
    ep.add_line((1000, 1200), (900, 1200))
    msp.add_solid([(200, 1000), (250, 1000), (200, 1050), (250, 1050)])
    msp.add_leader([(300, 1000), (350, 1050), (400, 1050)])
    msp.add_xline((0, 0), (1, 1))
    msp.add_ray((0, 0), (1, -1))
    msp.add_3dface([(0, 0, 0), (10, 0, 0), (10, 10, 5), (0, 10, 5)])
    # Left out: an image needs its IMAGEDEF object.
    imgdef = doc.add_image_def(filename="photo.png", size_in_pixel=(640, 480))
    msp.add_image(imgdef, insert=(500, 1000), size_in_units=(64, 48))
    # Paper space.
    doc.layout("Layout1").add_line((0, 0), (10, 10))


def floor_plan(doc):
    """A floor plan with the content that depends on OBJECTS: images, a wipeout, a multiline,
    a multileader, a group, XDATA and an extension dictionary, a text style, and two layouts
    with viewports."""
    from ezdxf.math import Vec2
    from ezdxf.render import mleader

    for name, colour in (("A-WALL", 1), ("A-DOOR", 3), ("A-ANNO", 7), ("A-GRID", 8)):
        doc.layers.add(name, color=colour)
    doc.styles.new("ROOMS", dxfattribs={"font": "arial.ttf", "width": 0.9})
    msp = doc.modelspace()
    walls = [((0, 0), (6000, 0)), ((6000, 0), (6000, 4000)), ((6000, 4000), (0, 4000)), ((0, 4000), (0, 0))]
    lines = [msp.add_line(a, b, dxfattribs={"layer": "A-WALL"}) for a, b in walls]
    msp.add_lwpolyline([(3000, 0), (3000, 4000)], dxfattribs={"layer": "A-WALL"})
    msp.add_mtext("Kitchen", dxfattribs={"layer": "A-ANNO", "style": "ROOMS", "char_height": 250}).set_location((1000, 2000))
    msp.add_linear_dim(base=(0, -500), p1=(0, 0), p2=(6000, 0), dxfattribs={"layer": "A-ANNO"}).render()
    for x in range(0, 6001, 3000):
        msp.add_line((x, -1000), (x, 5000), dxfattribs={"layer": "A-GRID"})

    imgdef = doc.add_image_def(filename="site.png", size_in_pixel=(800, 600))
    msp.add_image(imgdef, insert=(7000, 0), size_in_units=(4000, 3000))
    wipeout = msp.add_wipeout([(500, 500), (1500, 500), (1500, 1200), (500, 1200)])
    doc.appids.new("AIO_TEST")
    wipeout.set_xdata("AIO_TEST", [(1000, "room tag"), (1070, 3)])
    mline = msp.add_mline([(0, 4500), (6000, 4500)], dxfattribs={"layer": "A-WALL"})
    xdict = mline.new_extension_dict()
    xrec = xdict.add_xrecord("AIO_NOTE")
    xrec.extend([(1, "kept with the multiline"), (40, 2.5)])
    ml = msp.add_multileader_mtext("Standard")
    ml.set_content("Store", char_height=200)
    ml.add_leader_line(mleader.ConnectionSide.left, [Vec2(4500, 1000)])
    ml.build(insert=Vec2(5000, 1500))
    group = doc.groups.new("WALLS")
    group.extend([lines[0], wipeout])

    for name, frozen in (("Plan A1", []), ("Detail", ["A-GRID"])):
        layout = doc.layouts.new(name)
        vp = layout.add_viewport(center=(150, 100), size=(250, 180), view_center_point=(3000, 2000), view_height=5000)
        vp.frozen_layers = frozen
        layout.add_text("Title: " + name, height=5).set_placement((20, 10))


def save(doc, out, name, binary=False):
    path = out / name
    if binary:
        doc.saveas(path, fmt="bin")
    else:
        doc.saveas(path)
    print("wrote", path)


def main():
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "tests/fixtures/dxf")
    out.mkdir(parents=True, exist_ok=True)

    doc = ezdxf.new("R2013", setup=True, units=4)
    layers(doc)
    common(doc, doc.modelspace())
    modern(doc, doc.modelspace())
    save(doc, out, "full_r2013.dxf")
    save(doc, out, "full_r2013_binary.dxf", binary=True)

    doc = ezdxf.new("R2013", setup=True, units=4)
    floor_plan(doc)
    save(doc, out, "floorplan_r2013.dxf")

    doc = ezdxf.new("R2000", setup=True, units=1)  # inches
    layers(doc)
    common(doc, doc.modelspace())
    doc.header["$DWGCODEPAGE"] = "ANSI_1252"
    doc.modelspace().add_text("Café crème", dxfattribs={"height": 0.25}).set_placement((0, -2))
    save(doc, out, "inches_r2000_cp1252.dxf")

    doc = ezdxf.new("R12", setup=True)
    layers(doc)
    common(doc, doc.modelspace())
    doc.modelspace().add_polyline2d([(0, 800, 0, 0, 0.5), (50, 850), (100, 800)], format="xyseb")
    doc.modelspace().add_solid([(200, 1000), (250, 1000), (200, 1050)])
    save(doc, out, "basic_r12.dxf")


if __name__ == "__main__":
    main()
