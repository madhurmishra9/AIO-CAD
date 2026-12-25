// SPDX-License-Identifier: GPL-3.0-or-later
// Schema 5 (ADR-021): sketches, bodies and features as data: what is valid, what joins to a sketch,
// and the file format. What features do to solids is tested in tests/part.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <limits>

#include "document/anchors.h"
#include "document/document.h"
#include "document/rule_state.h"
#include "document/suggest.h"
#include "document/shapes.h"
#include "document/sketch_drawing.h"
#include "error.h"
#include "io/aiocad_file.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

// A sketched rectangle, extruded, with one edge rounded.
struct Rounded {
  Document d;
  EntityId sketch, body, extrude, fillet, sides[4];
  Rounded() {
    d.begin("part");
    sketch = d.create("sketch");
    const Point p[] = {{0, 0}, {120, 0}, {120, 80}, {0, 80}};
    for (int i = 0; i < 4; ++i) {
      sides[i] = d.create("line");
      d.set(sides[i], "owner", Ref{sketch});
      d.set(sides[i], "start", p[i]);
      d.set(sides[i], "end", p[(i + 1) % 4]);
    }
    body = d.create("body");
    extrude = d.create("extrude");
    d.set(extrude, "sketch", Ref{sketch});
    d.set(extrude, "body", Ref{body});
    d.set(extrude, "order", 1.0);
    fillet = d.create("fillet");
    d.set(fillet, "body", Ref{body});
    d.set(fillet, "order", 2.0);
    d.set(fillet, "edges", Shapes{edge()});
    d.commit();
  }
  ShapeRef edge() const { return {"edge", body, "3/4&3/5", "3/end", {1, 0, 0, 20, 40, 0, 0, 1}}; }
  // The message a change is refused with; "" if it isn't.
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
  EntityId rule(const char* kind, Anchors a) {
    d.begin("constrain");
    const EntityId id = d.create("constraint");
    d.set(id, "kind", std::string(kind));
    d.set(id, "anchors", std::move(a));
    try {
      d.commit();
    } catch (...) {
      d.abort();
      throw;
    }
    return id;
  }
};

bool says(const std::string& message, const char* what) { return message.find(what) != std::string::npos; }

}  // namespace

TEST(Schema5, NewObjects) {
  Rounded p;
  EXPECT_EQ(p.d.get(p.sketch)->name, "Sketch 1");
  EXPECT_EQ(p.d.get(p.body)->name, "Body 1");
  EXPECT_EQ(p.d.get(p.extrude)->name, "Extrude 1");
  EXPECT_EQ(std::get<Ref>(p.d.get(p.body)->props.at("layer")).id, kDefaultLayer);
  p.d.undo();
  EXPECT_EQ(p.d.size(), 2u);
  p.d.redo();
  EXPECT_EQ(std::get<Shapes>(p.d.get(p.fillet)->props.at("edges")), Shapes{p.edge()});
}

TEST(Schema5, RefusesWhatCantBe) {
  Rounded p;
  const auto with = [&](auto change) {
    ShapeRef s = p.edge();
    change(s);
    return p.change(p.fillet, "edges", Shapes{s});
  };
  EXPECT_TRUE(says(p.change(p.fillet, "edges", Shapes{}), "at least one edge"));
  EXPECT_TRUE(says(with([](auto& s) { s.kind = "face"; }), "can't refer to 'face'"));
  EXPECT_TRUE(says(with([](auto& s) { s.of = 999; }), "missing body"));
  EXPECT_TRUE(says(with([&](auto& s) { s.of = p.sketch; }), "missing body"));
  EXPECT_TRUE(says(with([](auto& s) { s.name = ""; }), "invalid name"));
  EXPECT_TRUE(says(with([](auto& s) { s.name = "a\nb"; }), "invalid name"));
  EXPECT_TRUE(says(with([](auto& s) { s.name = std::string(kMaxShapeName + 1, 'a'); }), "invalid name"));
  EXPECT_TRUE(says(with([](auto& s) { s.hint = {1, 2}; }), "invalid shape"));
  EXPECT_TRUE(says(with([](auto& s) { s.hint[3] = std::numeric_limits<double>::infinity(); }), "invalid shape"));
  EXPECT_EQ(with([](auto& s) { s.hint = {}; }), "");
  EXPECT_TRUE(says(p.change(p.fillet, "radius", 0.0), "greater than 0"));
  EXPECT_TRUE(says(p.change(p.extrude, "extent", std::string("to_face")), "goes up to"));
  EXPECT_TRUE(says(p.change(p.extrude, "sketch", Ref{p.body}), "must point to a sketch"));
  EXPECT_TRUE(says(p.change(p.sketch, "plane", std::string("face")), "drawn on"));
  EXPECT_TRUE(says(p.change(kDocumentEntity, "rollback", Ref{p.body}), "must point to a sketch or extrude"));
  EXPECT_EQ(p.change(kDocumentEntity, "rollback", Ref{p.fillet}), "");
}

TEST(Schema5, WhatIsUsedStays) {
  Rounded p;
  const auto remove = [&](std::vector<EntityId> ids) -> std::string {
    p.d.begin("delete");
    try {
      for (EntityId id : ids) p.d.remove(id);
      p.d.commit();
    } catch (const Error& e) {
      p.d.abort();
      return e.what();
    }
    return "";
  };
  EXPECT_TRUE(says(remove({p.sketch}), "still used"));
  EXPECT_TRUE(says(remove({p.body, p.extrude}), "still used by fillet"));  // by its edge and its body
  EXPECT_EQ(remove({p.fillet}), "");
  EXPECT_EQ(remove({p.body, p.extrude, p.sketch, p.sides[0], p.sides[1], p.sides[2], p.sides[3]}), "");
}

TEST(Schema5, SketchesHoldCurvesOnly) {
  Rounded p;
  p.d.begin("text");
  p.d.set(p.d.create("text"), "owner", Ref{p.sketch});
  EXPECT_THROW(p.d.commit(), Error);
  p.d.begin("curves");
  for (const char* t : {"point", "line", "circle", "arc", "ellipse", "spline", "polyline", "dimension"}) {
    p.d.set(p.d.create(t), "owner", Ref{p.sketch});
  }
  EXPECT_NO_THROW(p.d.commit());
}

TEST(Schema5, ConstraintsInASketch) {
  Rounded p;
  for (int i = 0; i < 4; ++i) {
    p.rule("coincident", {{p.sides[i], "end"}, {p.sides[(i + 1) % 4], "start"}});
    p.rule(i % 2 ? "vertical" : "horizontal", {{p.sides[i], ""}});
  }
  RuleStates states;
  EXPECT_EQ(states.analyse(p.d).dof, 4);
  p.rule("coincident", {{p.sides[0], "start"}, {p.sketch, "origin"}});
  EXPECT_EQ(states.analyse(p.d).dof, 2);
  // The corner stays on the origin when the far one moves.
  p.d.begin("drag");
  p.d.set(p.sides[1], "end", Point{150, 90});
  p.d.commit();
  EXPECT_EQ(std::get<Point>(p.d.get(p.sides[0])->props.at("start")), (Point{0, 0}));
  EXPECT_NEAR(std::get<Point>(p.d.get(p.sides[0])->props.at("end")).x, 150, 1e-9);
  // Objects are attached to others of the same sketch only.
  p.d.begin("outside");
  const EntityId other = p.d.create("line");
  p.d.commit();
  EXPECT_THROW(p.rule("parallel", {{p.sides[0], ""}, {other, ""}}), Error);
  EXPECT_THROW(p.rule("parallel", {{other, ""}, {p.sketch, "xaxis"}}), Error);
  EXPECT_THROW(p.rule("fixed", {{p.sketch, "origin"}}), Error);
  // The drawing has a state of its own: another line's horizontal is none of the sketch's.
  p.rule("horizontal", {{other, ""}});
  const RuleState all = states.analyse(p.d), sketch = states.analyse(p.d, {}, p.sketch),
                  drawing = states.analyse(p.d, {}, kNoEntity);
  EXPECT_EQ(sketch.dof, 2);
  EXPECT_EQ(drawing.dof, 3);
  EXPECT_EQ(all.dof, 5);
  EXPECT_EQ(sketch.glyphs.size() + 1, all.glyphs.size());
  EXPECT_EQ(drawing.glyphs.size(), 1u);
  EXPECT_EQ(drawing.free, std::set<EntityId>{other});
  EXPECT_FALSE(sketch.free.count(other));
  EXPECT_EQ(p.d.listIn("line", kNoEntity), std::vector<EntityId>{other});
  EXPECT_EQ(p.d.listIn("line", p.sketch).size() + 1, p.d.list("line").size());
  EXPECT_EQ(p.d.listIn("constraint", kNoEntity).size(), 1u);
  EXPECT_EQ(p.d.listIn("constraint", p.sketch).size() + 1, p.d.list("constraint").size());
  // Its origin and axes can be picked.
  EXPECT_EQ(nearestPart(p.d, p.sketch, {40, 3}, false), "origin");
  EXPECT_EQ(nearestPart(p.d, p.sketch, {40, 3}, true), "xaxis");
  EXPECT_EQ(nearestPart(p.d, p.sketch, {1, -3}, true), "yaxis");
}

TEST(Schema5, ASketchsAxes) {
  Document d;
  d.begin("sketch");
  const EntityId s = d.create("sketch");
  const EntityId a = d.create("circle"), b = d.create("circle");
  d.set(a, "centre", Point{30, 10});
  d.set(b, "centre", Point{-28, 11});
  for (EntityId id : {a, b}) d.set(id, "owner", Ref{s});
  const EntityId r = d.create("constraint");
  d.set(r, "kind", std::string("symmetric"));
  d.set(r, "anchors", Anchors{{a, "centre"}, {b, "centre"}, {s, "yaxis"}});
  d.commit();
  const Point p = std::get<Point>(d.get(a)->props.at("centre")), q = std::get<Point>(d.get(b)->props.at("centre"));
  EXPECT_NEAR(p.x, -q.x, 1e-7);
  EXPECT_NEAR(p.y, q.y, 1e-7);
  // Two shapes that only share the origin are solved apart.
  d.begin("two");
  for (EntityId id : {a, b}) {
    const EntityId k = d.create("constraint");
    d.set(k, "kind", std::string("point_on_curve"));
    d.set(k, "anchors", Anchors{{id, "centre"}, {s, "xaxis"}});
  }
  d.remove(r);
  d.commit();
  RuleStates states;
  EXPECT_EQ(states.analyse(d).groups, 2u);
}

TEST(Schema5, ProjectedCurvesStay) {
  Rounded p;
  p.d.begin("project");
  const EntityId id = p.d.create("projection");
  p.d.set(id, "anchors", Anchors{{p.sides[2], ""}});
  p.d.set(id, "source", Shapes{p.edge()});
  p.d.commit();
  EXPECT_TRUE(says(p.change(p.sides[2], "end", Point{-10, 90}), "fixed in place"));
  p.d.begin("delete");
  p.d.remove(p.sides[2]);
  p.d.commit();
  EXPECT_FALSE(p.d.get(id));  // goes with its curve
}

TEST(Schema5, ASketchAsADrawing) {
  Rounded p;
  p.rule("horizontal", {{p.sides[0], ""}});
  p.d.begin("more");
  const EntityId layer = p.d.create("layer", "Cut");
  p.d.set(p.sides[0], "layer", Ref{layer});
  const EntityId guide = p.d.create("line"), away = p.d.create("line"), dim = p.d.create("dimension");
  p.d.set(guide, "owner", Ref{p.sketch});
  p.d.set(guide, "construction", true);
  p.d.set(dim, "owner", Ref{p.sketch});
  p.d.commit();
  const auto out = sketchAsDrawing(p.d, p.sketch);
  EXPECT_EQ(out->listIn("line", 0), (std::vector<EntityId>(p.sides, p.sides + 4)));
  EXPECT_TRUE(out->list("sketch").empty() && out->list("constraint").empty() && out->list("dimension").empty());
  EXPECT_FALSE(out->get(guide) || out->get(away) || out->get(p.body));
  EXPECT_TRUE(out->get(p.sides[0])->props.at("layer") == Value(Ref{layer}));
  EXPECT_FALSE(out->dirty());

  EXPECT_THROW((void)sketchAsDrawing(p.d, p.body), Error);
  p.d.begin("empty");
  const EntityId empty = p.d.create("sketch");
  p.d.commit();
  EXPECT_THROW((void)sketchAsDrawing(p.d, empty), Error);
}

TEST(Schema5, ShapesAsText) {
  const Shapes s{{"edge", 7, "3/4&3/5", "", {1, 0.1, 0, 20, 40, 0, 0, 1}}, {"area", 3, "12+ 15-", "", {}}};
  EXPECT_EQ(parseShapes(shapesText(s)), s);
  EXPECT_EQ(parseShapes("[]"), Shapes{});
  for (const char* no : {"", "{}", "[1]", "[{}]", R"([{"kind":"edge","of":-1,"name":"a","around":"","hint":[]}])",
                         R"([{"kind":"edge","of":1,"name":"a","around":"","hint":["x"]}])"}) {
    EXPECT_THROW(parseShapes(no), Error) << no;
  }
}

TEST(Schema5, Files) {
  Rounded p;
  const auto bytes = io::serialize(p.d.snapshotForSave());
  auto back = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(back->snapshot(), p.d.snapshot());
  const std::string text = io::documentJson(p.d.snapshotForSave());
  const auto with = [&](const std::string& from, const std::string& to) {
    std::string t = text;
    const size_t i = t.find(from);
    EXPECT_NE(i, std::string::npos) << from;
    return t.replace(i, from.size(), to);
  };
  const std::string name = "\"3/4&3/5\"";
  for (const char* to : {"7", "null", "\"\"", "\"\\u0000\"", "\"a\",\"b\""}) {
    EXPECT_THROW(io::documentFromJson(with(name, to), io::kSchemaVersion), Error) << to;
  }
}

TEST(Schema5, Schema4FilesUpgrade) {
  // Written by M4's code (the M4 fuzz seed) and never regenerated.
  std::ifstream f(AIOCAD_FIXTURES_DIR "/schema4_rules.aiocad", std::ios::binary);
  ASSERT_TRUE(f) << "fixture missing";
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  auto d = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(d->list("constraint").size(), 4u);
  EXPECT_EQ(std::get<Ref>(d->get(kDocumentEntity)->props.at("rollback")).id, kNoEntity);
  EXPECT_FALSE(d->dirty());
}
