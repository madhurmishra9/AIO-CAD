// SPDX-License-Identifier: GPL-3.0-or-later
// Schema 6 (ADR-022): sheets, views and what is drawn on them, as data: what is valid, what
// follows what, and the file format.
#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

#include "document/document.h"
#include "document/geometry.h"
#include "document/measure.h"
#include "document/sheets.h"
#include "draw2d/dimension.h"
#include "error.h"
#include "io/aiocad_file.h"

using namespace aiocad;
using namespace aiocad::doc;
using geom2d::Vec2;

namespace {

bool says(const std::string& message, const char* what) { return message.find(what) != std::string::npos; }

// A sheet with a front view of a part, the view beside it, and a section.
struct Sheeted {
  Document d;
  EntityId sheet, body, front, side, section;
  Sheeted() {
    d.begin("sheet");
    sheet = d.create("sheet");
    body = d.create("body");
    front = view();
    d.set(front, "scale", 2.0);
    d.set(front, "position", Point{100, 100});
    side = view();
    d.set(side, "parent", Ref{front});
    d.set(side, "align", std::string("horizontal"));
    d.set(side, "axes", axesValue(beside(*axesNamed("front"), Side::Right, true)));
    d.set(side, "position", Point{200, 40});
    section = view();
    d.set(section, "parent", Ref{front});
    d.set(section, "cut", Points{{30, 80, 0}, {30, -10, 0}});
    d.commit();
  }
  EntityId view() {
    const EntityId v = d.create("view");
    d.set(v, "owner", Ref{sheet});
    return v;
  }
  template <class T>
  T get(EntityId id, const char* prop) const {
    return std::get<T>(d.get(id)->props.at(prop));
  }
  std::string change(EntityId id, const char* prop, Value v) {
    d.begin("change");
    try {
      d.set(id, prop, std::move(v));
      d.commit();
    } catch (const Error& e) {
      d.abort();
      return e.what();
    }
    return "";
  }
  EntityId dimension(EntityId on, const char* kind = "aligned") {
    d.begin("dimension");
    const EntityId id = d.create("dimension");
    d.set(id, "owner", Ref{sheet});
    d.set(id, "view", Ref{on});
    d.set(id, "kind", std::string(kind));
    d.set(id, "shapes", Shapes{{"edge", body, "3/4&3/5", "", {}}});
    d.commit();
    return id;
  }
};

void near(const Vec3& a, const Vec3& b) {
  for (int i = 0; i < 3; ++i) EXPECT_NEAR(a[size_t(i)], b[size_t(i)], 1e-12);
}

}  // namespace

// What a view shows, by hand: x to the right, y up, z towards the viewer.
TEST(Sheets, Directions) {
  near(axesNamed("front")->z, {0, -1, 0});
  near(axesNamed("back")->z, {0, 1, 0});
  near(axesNamed("right")->z, {1, 0, 0});
  near(axesNamed("left")->z, {-1, 0, 0});
  near(axesNamed("top")->z, {0, 0, 1});
  near(axesNamed("bottom")->z, {0, 0, -1});
  const Axes iso = *axesNamed("iso");
  EXPECT_NEAR(iso.seen({0, 0, 1}).x, 0, 1e-12);  // upright stays upright
  EXPECT_GT(iso.seen({0, 0, 1}).y, 0.8);
  for (const char* n : {"front", "back", "left", "right", "top", "bottom", "iso"}) {
    const Axes a = *axesNamed(n);
    near(cross(a.x, a.y), a.z);
    EXPECT_EQ(axesName(a), n);
  }
  EXPECT_FALSE(axesNamed("inside"));
}

// ISO 5456-2: in first angle the view from the left stands on the right, and the one from above
// below. In third angle each stands on its own side.
TEST(Sheets, ViewsBesideEachOther) {
  const Axes front = *axesNamed("front");
  const auto name = [&](Side s, bool first) { return axesName(beside(front, s, first)); };
  EXPECT_EQ(name(Side::Right, true), "left");
  EXPECT_EQ(name(Side::Left, true), "right");
  EXPECT_EQ(name(Side::Below, true), "top");
  EXPECT_EQ(name(Side::Above, true), "bottom");
  EXPECT_EQ(name(Side::Right, false), "right");
  EXPECT_EQ(name(Side::Left, false), "left");
  EXPECT_EQ(name(Side::Above, false), "top");
  EXPECT_EQ(name(Side::Below, false), "bottom");
  // The direction they share runs the same way in both.
  for (bool first : {true, false}) {
    near(beside(front, Side::Right, first).y, front.y);
    near(beside(front, Side::Above, first).x, front.x);
    // There and back again.
    const Axes back = beside(beside(front, Side::Right, first), Side::Left, first);
    near(back.x, front.x), near(back.y, front.y), near(back.z, front.z);
  }
}

TEST(Sheets, Sections) {
  const Axes front = *axesNamed("front");
  // Upright, whichever way it is drawn: looks to the right (+X), what is high stays high.
  for (const auto& [a, b] : {std::pair{Vec2{30, 0}, Vec2{30, 50}}, std::pair{Vec2{30, 50}, Vec2{30, 0}}}) {
    const auto [s, at] = cutAlong(front, a, b, false);
    EXPECT_EQ(axesName(s), "left");
    EXPECT_NEAR(at, -30, 1e-12);  // x = 30, seen along -X
    EXPECT_NEAR(s.depth({30, 7, 9}), at, 1e-12);
  }
  EXPECT_EQ(axesName(cutAlong(front, {30, 0}, {30, 50}, true).first), "right");
  // Level: looks up (+Z) from below, or down.
  EXPECT_EQ(axesName(cutAlong(front, {0, 20}, {50, 20}, false).first), "bottom");
  EXPECT_EQ(axesName(cutAlong(front, {0, 20}, {50, 20}, true).first), "top");
  EXPECT_NEAR(cutAlong(front, {0, 20}, {50, 20}, true).second, 20, 1e-12);
  // Slanting: still a right-handed set of unit vectors, with the cut across the view.
  const auto [s, at] = cutAlong(front, {0, 0}, {40, 30}, false);
  near(cross(s.x, s.y), s.z);
  near(s.x, {0.8, 0, 0.6});
  EXPECT_NEAR(at, 0, 1e-12);
}

TEST(Sheets, PaperAndFrame) {
  Sheeted p;
  EXPECT_EQ(p.d.get(p.sheet)->name, "Sheet 1");
  EXPECT_EQ(sheetSize(*p.d.get(p.sheet)), (Vec2{420, 297}));
  EXPECT_EQ(sheetFrame(*p.d.get(p.sheet)).min, (Vec2{20, 10}));
  EXPECT_EQ(sheetFrame(*p.d.get(p.sheet)).max, (Vec2{410, 287}));
  EXPECT_EQ(p.change(p.sheet, "landscape", false), "");
  EXPECT_EQ(sheetSize(*p.d.get(p.sheet)), (Vec2{297, 420}));
  EXPECT_TRUE(says(p.change(p.sheet, "paper", std::string("A9")), "isn't a valid") ||
              says(p.change(p.sheet, "paper", std::string("A9")), "not a valid paper"));
  EXPECT_TRUE(says(p.change(p.sheet, "margin", 280.0), "no room"));
}

TEST(Sheets, ViewsFollowTheirParent) {
  Sheeted p;
  // Beside the front view: at its scale, and the part's origin as high.
  EXPECT_EQ(p.get<double>(p.side, "scale"), 2);
  EXPECT_EQ(p.get<Point>(p.side, "position"), (Point{200, 100}));
  // The section got its direction from the cut, and keeps its own scale and place.
  EXPECT_EQ(axesName(axesOf(*p.d.get(p.section))), "left");
  EXPECT_NEAR(p.get<double>(p.section, "cut_at"), -30, 1e-12);
  EXPECT_EQ(p.get<double>(p.section, "scale"), 1);

  // One edit, one undo step, with what followed.
  EXPECT_EQ(p.change(p.front, "position", Point{100, 150}), "");
  EXPECT_EQ(p.get<Point>(p.side, "position"), (Point{200, 150}));
  EXPECT_EQ(p.change(p.front, "scale", 5.0), "");
  EXPECT_EQ(p.get<double>(p.side, "scale"), 5);
  p.d.undo();
  p.d.undo();
  EXPECT_EQ(p.get<Point>(p.side, "position"), (Point{200, 100}));
  EXPECT_EQ(p.get<double>(p.side, "scale"), 2);
  // Along its line it can be moved, off it not.
  EXPECT_EQ(p.change(p.side, "position", Point{260, 33}), "");
  EXPECT_EQ(p.get<Point>(p.side, "position"), (Point{260, 100}));
  // A target higher up in the part lies higher on the sheet.
  EXPECT_EQ(p.change(p.side, "target", Point{0, 20}), "");
  EXPECT_EQ(p.get<Point>(p.side, "position"), (Point{260, 110}));
  // Turned: the section looks the other way.
  EXPECT_EQ(p.change(p.section, "flip", true), "");
  EXPECT_EQ(axesName(axesOf(*p.d.get(p.section))), "right");
}

TEST(Sheets, RefusesWhatCantBe) {
  Sheeted p;
  EXPECT_TRUE(says(p.change(p.front, "axes", Numbers{1, 0, 0, 1, 0, 0}), "right angles"));
  EXPECT_TRUE(says(p.change(p.front, "axes", Numbers{1, 0, 0}), "6 numbers"));
  EXPECT_TRUE(says(p.change(p.front, "scale", 0.0), "at least"));
  EXPECT_TRUE(says(p.change(p.front, "width", 50.0), "both a width and a height"));
  EXPECT_TRUE(says(p.change(p.front, "kind", std::string("model")), "needs a size"));
  EXPECT_TRUE(says(p.change(p.front, "align", std::string("vertical")), "in line with"));
  EXPECT_TRUE(says(p.change(p.front, "parent", Ref{p.side}), "depends on itself"));
  EXPECT_TRUE(says(p.change(p.front, "parent", Ref{p.front}), "depends on itself"));
  EXPECT_TRUE(says(p.change(p.front, "hidden", Refs{p.sheet}), "points to something else"));
  EXPECT_TRUE(says(p.change(p.front, "hidden", Refs{999}), "points to something else"));
  EXPECT_TRUE(says(p.change(p.section, "cut", Points{{1, 1, 0}}), "two different points"));
  EXPECT_TRUE(says(p.change(p.section, "cut", Points{{1, 1, 0}, {1, 1, 0}}), "different points") ||
              says(p.change(p.section, "cut", Points{{1, 1, 0}, {1, 1, 0}}), "right angles"));
  EXPECT_TRUE(says(p.change(p.front, "owner", Ref{0}), "missing"));
  EXPECT_EQ(p.change(p.front, "hidden", Refs{p.body, kDefaultLayer}), "");
}

TEST(Sheets, WhatIsOnThem) {
  Sheeted p;
  const EntityId dim = p.dimension(p.front);
  EXPECT_TRUE(says(p.change(dim, "driving", true), "drive"));
  EXPECT_TRUE(says(p.change(dim, "view", Ref{0}), "on a view"));
  p.d.begin("another");
  const EntityId other = p.d.create("sheet");
  p.d.commit();
  EXPECT_TRUE(says(p.change(dim, "owner", Ref{other}), "another sheet"));
  EXPECT_TRUE(says(p.change(p.side, "owner", Ref{other}), "another sheet"));
  // A section may stand on another sheet than the view it cuts.
  EXPECT_EQ(p.change(p.section, "owner", Ref{other}), "");
  // Draft's objects, and a sheet's own.
  p.d.begin("draw");
  for (const char* t : {"line", "text", "hatch", "leader", "centre_mark", "table", "field"}) {
    p.d.set(p.d.create(t), "owner", Ref{p.sheet});
  }
  EXPECT_NO_THROW(p.d.commit());
}

TEST(Sheets, WhatGoesWithASheet) {
  Sheeted p;
  const EntityId dim = p.dimension(p.front), beside = p.dimension(p.side);
  p.d.begin("line");
  const EntityId line = p.d.create("line");
  p.d.set(line, "owner", Ref{p.sheet});
  p.d.commit();
  const size_t all = p.d.size();
  const auto remove = [&](EntityId id) {
    p.d.begin("delete");
    p.d.remove(id);
    p.d.commit();
  };
  // A view takes what is on it. The views beside it stay as they are.
  const Axes section = axesOf(*p.d.get(p.section));
  remove(p.front);
  EXPECT_FALSE(p.d.get(dim));
  EXPECT_TRUE(p.d.get(beside));
  EXPECT_EQ(p.get<Ref>(p.side, "parent").id, kNoEntity);
  EXPECT_EQ(p.get<std::string>(p.side, "align"), "none");
  EXPECT_EQ(p.get<Point>(p.side, "position"), (Point{200, 100}));
  EXPECT_EQ(axesName(axesOf(*p.d.get(p.section))), axesName(section));
  p.d.undo();
  EXPECT_EQ(p.d.size(), all);
  // A sheet takes everything.
  remove(p.sheet);
  EXPECT_EQ(p.d.size(), 3u);  // settings, layer 0 and the body
  p.d.undo();
  EXPECT_EQ(p.d.size(), all);
  EXPECT_TRUE(p.d.get(line));
}

// Decision 5: a dimension whose edge is gone stays, marked.
TEST(Sheets, DimensionsOfAPartThatIsGone) {
  Sheeted p;
  const EntityId dim = p.dimension(p.front);
  p.d.begin("mark");
  const EntityId mark = p.d.create("centre_mark"), leader = p.d.create("leader");
  for (EntityId id : {mark, leader}) {
    p.d.set(id, "owner", Ref{p.sheet});
    p.d.set(id, "view", Ref{p.front});
    p.d.set(id, "shapes", Shapes{{"edge", p.body, "3/4&3/5", "", {}}});
  }
  p.d.commit();
  EXPECT_EQ(p.change(p.front, "hidden", Refs{p.body}), "");
  p.d.begin("delete");
  p.d.remove(p.body);
  p.d.commit();
  EXPECT_TRUE(p.get<Shapes>(dim, "shapes").empty());
  EXPECT_TRUE(p.get<bool>(dim, "lost"));
  EXPECT_TRUE(p.get<Shapes>(leader, "shapes").empty());
  EXPECT_FALSE(p.d.get(mark));
  EXPECT_TRUE(p.get<Refs>(p.front, "hidden").empty());
  p.d.undo();
  EXPECT_FALSE(p.get<bool>(dim, "lost"));
  EXPECT_EQ(p.get<Shapes>(dim, "shapes").size(), 1u);
}

// A dimension on a view of the drawing measures the drawing, and follows it.
TEST(Sheets, DimensionOfTheDrawing) {
  Document d;
  d.begin("sheet");
  const EntityId line = d.create("line");
  d.set(line, "end", Point{3000, 0});
  const EntityId sheet = d.create("sheet"), v = d.create("view"), dim = d.create("dimension");
  d.set(v, "owner", Ref{sheet});
  d.set(v, "kind", std::string("model"));
  d.set(v, "width", 100.0);
  d.set(v, "height", 50.0);
  d.set(v, "scale", 50.0);
  d.set(dim, "owner", Ref{sheet});
  d.set(dim, "view", Ref{v});
  d.set(dim, "anchors", Anchors{{line, ""}});
  d.commit();
  EXPECT_EQ(measure(*d.get(dim)), 3000);
  d.begin("longer");
  d.set(line, "end", Point{4500, 0});
  d.commit();
  EXPECT_EQ(measure(*d.get(dim)), 4500);
}

TEST(Sheets, Ordinate) {
  Document d;
  d.begin("ordinate");
  const EntityId id = d.create("dimension");
  d.set(id, "kind", std::string("ordinate"));
  d.set(id, "points", Points{{10, 10, 0}, {45, 30, 0}, {45, 60, 0}});
  d.commit();
  const draw2d::DimStyle style;
  EXPECT_EQ(draw2d::dimensionText(*d.get(id), style), "35");
  d.begin("up");
  d.set(id, "rotation", 90.0);
  d.commit();
  EXPECT_EQ(draw2d::dimensionText(*d.get(id), style), "20");
  // Upright: the text goes on from the end of the line, reading upwards.
  d.begin("across");
  d.set(id, "rotation", 0.0);
  d.commit();
  std::vector<Entity> texts;
  EXPECT_EQ(draw2d::dimensionMarks(*d.get(id), style, 0.01, &texts).strokes.size(), 1u);
  ASSERT_EQ(texts.size(), 1u);
  EXPECT_NEAR(std::get<double>(texts[0].props.at("rotation")), 90, 1e-9);
  EXPECT_NEAR(std::get<Point>(texts[0].props.at("position")).y, 60 + style.textGap, 1e-9);
  EXPECT_EQ(std::get<std::string>(texts[0].props.at("halign")), "left");
  // The point itself is a fine place to measure from: 0.
  d.begin("zero");
  d.set(id, "points", Points{{10, 10, 0}, {10, 10, 0}, {10, 60, 0}});
  EXPECT_NO_THROW(d.commit());
}

TEST(Schema6, NewObjects) {
  Document d;
  const auto refused = [&](const char* type, const char* prop, Value v) -> std::string {
    d.begin("new");
    try {
      const EntityId id = d.create(type);
      d.set(id, prop, std::move(v));
      d.commit();
    } catch (const Error& e) {
      d.abort();
      return e.what();
    }
    return "";
  };
  EXPECT_TRUE(says(refused("table", "cells", Strings{"a"}), "text per cell"));
  EXPECT_TRUE(says(refused("table", "rows", Numbers{}), "row and a column"));
  EXPECT_TRUE(says(refused("table", "columns", Numbers{10, 0}), "greater than 0"));
  EXPECT_TRUE(says(refused("table", "columns", Numbers(kMaxTableLines + 1, 1.0)), "too many"));
  EXPECT_TRUE(says(refused("table", "cells", Strings{"\xff", "", "", ""}), "UTF-8"));
  EXPECT_TRUE(says(refused("leader", "points", Points{{0, 0, 0}}), "2 points"));
  EXPECT_TRUE(says(refused("field", "tag", std::string()), "name"));
  EXPECT_TRUE(says(refused("centre_mark", "points", Points{{1, 1, 0}, {1, 1, 0}}), "the same"));
  EXPECT_EQ(refused("table", "cells", Strings{"No.", "Part", "1", "Lid"}), "");
}

TEST(Schema6, RoundTrip) {
  Sheeted p;
  p.dimension(p.front, "ordinate");
  p.d.begin("more");
  p.d.set(p.front, "hidden", Refs{p.body});
  const EntityId t = p.d.create("table");
  p.d.set(t, "owner", Ref{p.sheet});
  p.d.set(t, "cells", Strings{"No.", "Größe", "1", ""});
  const EntityId block = p.d.create("block", "title"), in = p.d.create("insert");
  p.d.set(p.d.create("field"), "owner", Ref{block});
  p.d.set(in, "block", Ref{block});
  p.d.set(in, "fields", Strings{"FIELD", "Lid"});
  p.d.commit();
  const auto bytes = io::serialize(p.d.snapshotForSave());
  const auto back = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(back->snapshot(), p.d.snapshot());
  // A damaged file is refused, not repaired.
  p.d.begin("odd");
  p.d.set(in, "fields", Strings{"FIELD"});
  EXPECT_THROW(p.d.commit(), Error);
}

TEST(Schema6, UpgradesOlderFiles) {
  // What schema 5 had: no view on a dimension, no fields on an insert.
  const std::string v5 = R"({"next_id": 6, "entities": [
    {"id": 1, "type": "document", "name": "", "props": {"units": {"string": "mm"}, "current_layer": {"ref": 2}, "grid": {"number": 10}, "ltscale": {"number": 1}, "dim_text_height": {"number": 2.5}, "dim_arrow_size": {"number": 2.5}, "dim_ext_offset": {"number": 0.6}, "dim_ext_beyond": {"number": 1.2}, "dim_text_gap": {"number": 0.6}, "dim_precision": {"int": 2}, "north_angle": {"number": 90}, "wall_height": {"number": 3000}, "wall_thickness": {"number": 230}, "slab_thickness": {"number": 150}, "auto_dimensions": {"bool": true}, "rollback": {"ref": 0}}},
    {"id": 2, "type": "layer", "name": "0", "props": {"visible": {"bool": true}, "locked": {"bool": false}, "colour": {"colour": "#FFFFFFFF"}, "linetype": {"string": "continuous"}, "lineweight": {"int": -3}}},
    {"id": 3, "type": "block", "name": "B", "props": {"base": {"point": [0, 0]}, "source": {"string": ""}, "height": {"number": 0}}},
    {"id": 4, "type": "insert", "name": "", "props": {"block": {"ref": 3}, "position": {"point": [0, 0]}, "scale_x": {"number": 1}, "scale_y": {"number": 1}, "rotation": {"number": 0}, "layer": {"ref": 2}, "colour": {"colour": "#00000000"}, "linetype": {"string": ""}, "lineweight": {"int": -1}, "construction": {"bool": false}, "owner": {"ref": 0}}},
    {"id": 5, "type": "dimension", "name": "", "props": {"kind": {"string": "aligned"}, "points": {"points": [[0, 0, 0], [100, 0, 0], [50, 10, 0]]}, "rotation": {"number": 0}, "text": {"string": ""}, "anchors": {"anchors": []}, "driving": {"bool": false}, "length": {"number": 0}, "angle": {"number": 0}, "layer": {"ref": 2}, "colour": {"colour": "#00000000"}, "linetype": {"string": ""}, "lineweight": {"int": -1}, "construction": {"bool": false}, "owner": {"ref": 0}}}
  ]})";
  const auto d = io::documentFromJson(v5, 5);
  EXPECT_EQ(std::get<Ref>(d->get(5)->props.at("view")).id, kNoEntity);
  EXPECT_FALSE(std::get<bool>(d->get(5)->props.at("lost")));
  EXPECT_TRUE(std::get<Strings>(d->get(4)->props.at("fields")).empty());
  EXPECT_THROW(io::documentFromJson(v5, 6), Error);
}

TEST(Schema6, Limits) {
  Document d;
  d.begin("many");
  for (size_t i = 0; i <= kMaxSheets; ++i) d.create("sheet");
  try {
    d.commit();
    FAIL();
  } catch (const Error& e) {
    EXPECT_TRUE(says(e.what(), "at most 1000 sheets"));
  }
}
