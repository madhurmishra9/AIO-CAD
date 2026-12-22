#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Writes app/assets/library/library.json: AIO-CAD's own furniture and symbol drawings.
# Usage: tools/gen_library.py app/assets/library/library.json
# Frame: x along the item's back, y into the room; the back edge's centre is the origin.
import json, math, sys

def rect(x0, y0, x1, y1): return ["rect", x0, y0, x1, y1]
def rrect(x0, y0, x1, y1, r): return ["rrect", x0, y0, x1, y1, r]
def line(x0, y0, x1, y1): return ["line", x0, y0, x1, y1]
def circle(cx, cy, r): return ["circle", cx, cy, r]
def arc(cx, cy, r, a0, a1): return ["arc", cx, cy, r, a0, a1]
def oval(cx, cy, rx, ry, n=24):
    pts = []
    for i in range(n):
        t = 2 * math.pi * i / n
        pts += [round(cx + rx * math.cos(t), 1), round(cy + ry * math.sin(t), 1)]
    return ["poly", 1] + pts

def chair(cx, cy, facing_up=True, w=450, d=450):
    # A seat with a backrest on the side away from the table.
    x0, x1 = cx - w / 2, cx + w / 2
    y0, y1 = cy - d / 2, cy + d / 2
    back = line(x0, y0 + 80, x1, y0 + 80) if facing_up else line(x0, y1 - 80, x1, y1 - 80)
    return [rrect(x0, y0, x1, y1, 40), back]

items = []
def item(id, name, cat, layer, w, d, h, shapes, wall=True, keywords=""):
    items.append({"id": id, "name": name, "category": cat, "layer": layer, "width": w, "depth": d,
                  "height": h, "wall": wall, "keywords": keywords, "shapes": shapes})

def bed(id, name, w, kw):
    hw = w / 2
    pil = [rrect(-hw + 70, 120, -30, 520, 60), rrect(30, 120, hw - 70, 520, 60)] if w >= 1200 else \
          [rrect(-hw + 70, 120, hw - 70, 520, 60)]
    item(id, name, "Bedroom", "A-FURN", w, 2000, 500,
         [rect(-hw, 0, hw, 2000), rect(-hw, 0, hw, 80)] + pil +
         [line(-hw, 700, hw, 700), line(hw - 450, 700, hw, 1150)], keywords=kw)

bed("bed_double", "Double bed", 1500, "bed queen")
bed("bed_king", "King bed", 1800, "bed")
bed("bed_single", "Single bed", 900, "bed")
item("wardrobe", "Wardrobe", "Bedroom", "A-FURN", 1200, 600, 2100,
     [rect(-600, 0, 600, 600), line(-560, 300, 560, 300), line(0, 560, 0, 600),
      line(-450, 230, -380, 370), line(-200, 230, -130, 370), line(130, 230, 200, 370), line(380, 230, 450, 370)],
     keywords="closet cupboard")
item("bedside_table", "Bedside table", "Bedroom", "A-FURN", 450, 400, 550,
     [rect(-225, 0, 225, 400), circle(0, 200, 110)], keywords="nightstand")
item("desk", "Desk and chair", "Bedroom", "A-FURN", 1200, 1050, 750,
     [rect(-600, 0, 600, 600)] + chair(0, 780, facing_up=False), keywords="study table office")

def sofa(id, name, w, seats):
    hw = w / 2
    s = [rect(-hw, 0, hw, 900), rect(-hw, 0, hw, 200), rect(-hw, 0, -hw + 180, 900), rect(hw - 180, 0, hw, 900)]
    inner = (w - 360) / seats
    for i in range(seats):
        x0 = -hw + 180 + i * inner
        s.append(rrect(x0 + 10, 210, x0 + inner - 10, 880, 40))
    item(id, name, "Living", "A-FURN", w, 900, 800, s, keywords="couch settee")

sofa("sofa_3", "Three-seat sofa", 2100, 3)
sofa("sofa_2", "Two-seat sofa", 1500, 2)
sofa("armchair", "Armchair", 850, 1)
item("coffee_table", "Coffee table", "Living", "A-FURN", 1100, 600, 400,
     [rrect(-550, 0, 550, 600, 50)], wall=False, keywords="centre table")
item("tv_unit", "TV unit", "Living", "A-FURN", 1800, 450, 500,
     [rect(-1800 / 2, 0, 900, 450), rect(-600, 60, 600, 120)], keywords="television cabinet")

def dining(id, name, w, per_side):
    hw = w / 2
    s = [rect(-hw, 300, hw, 1100)]
    step = w / per_side
    for i in range(per_side):
        cx = -hw + step * (i + 0.5)
        s += chair(cx, 225, facing_up=True) + chair(cx, 1175, facing_up=False)
    item(id, name, "Dining", "A-FURN", w, 1400, 750, s, wall=False, keywords="table chairs")

dining("dining_4", "Dining table, 4 chairs", 1200, 2)
dining("dining_6", "Dining table, 6 chairs", 1800, 3)

item("counter", "Kitchen counter", "Kitchen", "A-FURN", 2400, 600, 900,
     [rect(-1200, 0, 1200, 600), line(-1200, 550, 1200, 550)], keywords="platform worktop cabinet")
item("kitchen_sink", "Kitchen sink", "Kitchen", "P-FIXT", 800, 500, 900,
     [rrect(-400, 0, 400, 500, 30), rrect(-340, 80, 340, 460, 60), circle(0, 270, 30), circle(0, 40, 25)],
     keywords="wash basin")
item("hob", "Hob", "Kitchen", "A-FURN", 600, 520, 900,
     [rect(-300, 0, 300, 520), circle(-140, 140, 90), circle(140, 140, 70), circle(-140, 380, 70),
      circle(140, 380, 90)], keywords="stove cooktop gas")
item("fridge", "Refrigerator", "Kitchen", "A-FURN", 700, 700, 1800,
     [rect(-350, 0, 350, 700), line(-350, 620, 350, 620), line(-250, 640, 250, 640)], keywords="fridge")

item("wc", "WC", "Bathroom", "P-FIXT", 400, 700, 400,
     [rrect(-200, 0, 200, 180, 30), oval(0, 450, 180, 250)], keywords="toilet commode water closet")
item("basin", "Wash basin", "Bathroom", "P-FIXT", 550, 450, 850,
     [rrect(-275, 0, 275, 450, 40), oval(0, 240, 200, 150), circle(0, 60, 25)], keywords="sink lavatory")
item("shower", "Shower tray", "Bathroom", "P-FIXT", 900, 900, 50,
     [rect(-450, 0, 450, 900), line(-450, 0, 450, 900), line(450, 0, -450, 900), circle(0, 450, 50)],
     keywords="shower")
item("bathtub", "Bathtub", "Bathroom", "P-FIXT", 1700, 750, 550,
     [rect(-850, 0, 850, 750), rrect(-780, 70, 780, 680, 200), circle(-650, 375, 35)], keywords="bath")

item("floor_trap", "Floor trap", "Plumbing", "P-PLUMB", 150, 150, 0,
     [circle(0, 75, 75), line(-53, 22, 53, 128), line(53, 22, -53, 128)], wall=False, keywords="drain gully nahani")
item("water_point", "Water point", "Plumbing", "P-PLUMB", 100, 100, 0,
     [circle(0, 50, 50), line(0, 0, 0, 100)], keywords="tap inlet")
item("inspection_chamber", "Inspection chamber", "Plumbing", "P-PLUMB", 450, 450, 0,
     [rect(-225, 0, 225, 450), line(-225, 0, 225, 450), line(225, 0, -225, 450)], wall=False,
     keywords="manhole")

item("socket", "Socket", "Electrical", "E-POWR", 200, 100, 0,
     [line(-100, 0, 100, 0), arc(0, 0, 100, 0, 180), line(-40, 30, -40, 70), line(40, 30, 40, 70)],
     keywords="power outlet plug")
item("switch", "Switch", "Electrical", "E-LITE", 300, 200, 0,
     [circle(0, 60, 40), line(28, 88, 110, 170), line(110, 170, 140, 140)], keywords="light switch")
item("light", "Light point", "Electrical", "E-LITE", 200, 200, 0,
     [circle(0, 100, 100), line(-71, 29, 71, 171), line(71, 29, -71, 171)], wall=False, keywords="lamp ceiling")
item("fan", "Ceiling fan", "Electrical", "E-LITE", 400, 400, 0,
     [circle(0, 200, 40)] + [line(round(40 * math.cos(a), 1), round(200 + 40 * math.sin(a), 1),
                                  round(200 * math.cos(a), 1), round(200 + 200 * math.sin(a), 1))
                             for a in (math.pi / 2, math.pi / 2 + 2 * math.pi / 3, math.pi / 2 + 4 * math.pi / 3)],
     wall=False, keywords="fan")

lib = {
    "format": "aiocad-library",
    "version": 1,
    "license": "GPL-3.0-or-later; AIO-CAD's own drawings",
    "frame": "x along the item's back, y into the room, mm; the back edge's centre is the origin",
    "layers": {"A-FURN": "808080FF", "P-FIXT": "2080C0FF", "P-PLUMB": "2060E0FF", "E-POWR": "E07000FF",
               "E-LITE": "C09000FF"},
    "items": items,
}
with open(sys.argv[1], "w") as f:
    json.dump(lib, f, indent=1)
    f.write("\n")
print(len(items), "items")
