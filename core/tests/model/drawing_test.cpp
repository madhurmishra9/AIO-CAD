// SPDX-License-Identifier: GPL-3.0-or-later
// Schema 2: 2D drawing entities, variables and expression bindings (ADR-013, ADR-017, ADR-018).
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>

#include "document/document.h"
#include "document/geometry.h"
#include "error.h"
#include "io/aiocad_file.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

double num(const Document& d, EntityId id, const char* p) { return std::get<double>(d.get(id)->props.at(p)); }

template <class F>
std::string failure(F f) {
  try {
    f();
  } catch (const Error& e) {
    return e.what();
  }
  return {};
}

// A document with one of every drawing entity, edited away from its defaults.
std::unique_ptr<Document> everything() {
  auto d = std::make_unique<Document>();
  d->begin("everything");
  const EntityId l = d->create("line");
  d->set(l, "start", Point{1, 2});
  d->set(l, "end", Point{3, -4.5});
  d->set(l, "linetype", std::string("dashed"));
  d->set(l, "lineweight", int64_t{35});
  const EntityId c = d->create("circle");
  d->set(c, "radius", 12.5);
  d->set(c, "colour", Colour{0xFF0000FF});
  const EntityId a = d->create("arc");
  d->set(a, "start_angle", 350.0);
  d->set(a, "end_angle", 20.0);
  const EntityId e = d->create("ellipse");
  d->set(e, "major", Point{0, 30});
  d->set(e, "ratio", 0.25);
  d->create("spline");
  const EntityId pl = d->create("polyline");
  d->set(pl, "vertices", Points{{0, 0, 0}, {10, 0, 1}, {10, 10, -0.5}, {0, 10, 0}});
  d->set(pl, "closed", true);
  const EntityId t = d->create("text");
  d->set(t, "text", std::string("Kitchen · 3.2 m²"));
  d->create("dimension");
  d->create("point");
  const EntityId b = d->create("block", "door");
  const EntityId inBlock = d->create("line");
  d->set(inBlock, "owner", Ref{b});
  const EntityId ins = d->create("insert");
  d->set(ins, "block", Ref{b});
  d->set(ins, "rotation", 90.0);
  const EntityId raw = d->create("dxf_raw");
  d->set(raw, "record", std::string("HATCH"));
  d->set(raw, "data", std::string("0\nHATCH\n8\n0\n"));
  const EntityId v = d->create("variable", "wall_t");
  d->set(v, "expression", std::string("230 mm"));
  d->setExpression(c, "radius", "wall_t / 2");
  d->commit();
  return d;
}

}  // namespace

TEST(Drawing, EveryTypeIsValidByDefault) {
  for (const auto& t : allTypes()) {
    // Features and projections refer to other objects, or to files: Schema5 and Schema8 test them.
    if (t.singleton || (t.step && t.name != "sketch") || t.name == "projection" || t.name == "mesh" || t.name == "instance" ||
        t.name == "mate") {
      continue;
    }
    Document d;
    d.begin("create");
    // An insert needs a block, an opening a wall.
    if (t.name == "insert" || t.name == "opening") {
      const bool insert = t.name == "insert";
      const EntityId host = d.create(insert ? "block" : "wall", insert ? "B" : "");
      d.set(d.create(t.name, ""), insert ? "block" : "wall", Ref{host});
    } else if (t.name == "view") {
      d.set(d.create("view"), "owner", Ref{d.create("sheet")});
    } else {
      const EntityId id = d.create(t.name, t.name == "variable" ? "x" : "");
      // A constraint needs something to constrain.
      if (t.name == "constraint") d.set(id, "anchors", Anchors{{d.create("line"), "start"}, {d.create("line"), "end"}});
    }
    EXPECT_NO_THROW(d.commit()) << t.name;
  }
}

TEST(Drawing, DrawablesGetTheCurrentLayer) {
  Document d;
  d.begin("layer");
  const EntityId l2 = d.create("layer", "walls");
  d.set(kDocumentEntity, "current_layer", Ref{l2});
  d.commit();
  d.begin("line");
  const EntityId l = d.create("line");
  const EntityId raw = d.create("dxf_raw");
  d.commit();
  EXPECT_EQ(std::get<Ref>(d.get(l)->props.at("layer")).id, l2);
  EXPECT_EQ(std::get<Ref>(d.get(raw)->props.at("layer")).id, kNoEntity);  // nullable: stays unset
  EXPECT_EQ(std::get<Ref>(d.get(l)->props.at("owner")).id, kNoEntity);    // model space
}

TEST(Drawing, GeometryChecks) {
  Document d;
  auto commitWith = [&](const char* type, const char* prop, Value v) {
    d.begin("x");
    const EntityId id = d.create(type);
    d.set(id, prop, std::move(v));
    return failure([&] { d.commit(); });
  };
  EXPECT_NE(commitWith("line", "end", Point{0, 0}).find("same point"), std::string::npos);
  EXPECT_NE(commitWith("circle", "radius", 0.0).find("greater than 0"), std::string::npos);
  EXPECT_NE(commitWith("ellipse", "ratio", 1.5).find("at most 1"), std::string::npos);
  EXPECT_NE(commitWith("ellipse", "major", Point{0, 0}).find("zero length"), std::string::npos);
  EXPECT_NE(commitWith("polyline", "vertices", Points{{0, 0, 0}}).find("2 vertices"), std::string::npos);
  EXPECT_NE(commitWith("spline", "knots", Numbers{0, 0, 0, 1}).find("knots"), std::string::npos);
  EXPECT_NE(commitWith("spline", "degree", int64_t{11}).find("at most 10"), std::string::npos);
  EXPECT_NE(commitWith("text", "text", std::string()).find("empty"), std::string::npos);
  EXPECT_NE(commitWith("dimension", "points", Points{{0, 0, 0}, {1, 0, 0}}).find("needs 3"), std::string::npos);
  EXPECT_NE(commitWith("line", "lineweight", int64_t{17}).find("line weight"), std::string::npos);
  EXPECT_NE(commitWith("line", "start", Point{std::nan(""), 0}).find("finite"), std::string::npos);
  EXPECT_NE(commitWith("line", "start", Point{2e9, 0}).find("too far"), std::string::npos);
  EXPECT_NE(commitWith("line", "owner", Ref{kDefaultLayer}).find("must point to a block"), std::string::npos);
  EXPECT_NE(commitWith("variable", "expression", std::string("1 +")).find("variable"), std::string::npos);
  // Unique names for blocks and variables; variable names must be identifiers.
  d.begin("b");
  d.create("block", "door");
  d.create("block", "door");
  EXPECT_NE(failure([&] { d.commit(); }).find("already a block"), std::string::npos);
  d.begin("v");
  d.create("variable", "2x");
  EXPECT_NE(failure([&] { d.commit(); }).find("can't name a variable"), std::string::npos);
  d.begin("v");
  d.create("variable", "m");  // a unit
  EXPECT_NE(failure([&] { d.commit(); }).find("can't name a variable"), std::string::npos);
}

TEST(Drawing, CurvesFromEntities) {
  auto d = everything();
  for (EntityId id : d->list()) {
    const Entity e = *d->get(id);
    if (!isCurveType(e.type)) continue;
    const auto curves = curvesOf(e);
    ASSERT_FALSE(curves.empty()) << e.type;
    for (const auto& c : curves) EXPECT_NO_THROW(geom2d::validate(c)) << e.type;
  }
  const Entity arc = *d->get(d->list("arc")[0]);
  const auto a = std::get<geom2d::Arc>(toCurve(arc));
  EXPECT_NEAR(geom2d::sweep(a.start, a.end), 30 * kDegToRad, 1e-12);
  const Entity pl = *d->get(d->list("polyline")[0]);
  EXPECT_EQ(curvesOf(pl).size(), 4u);  // closed: four segments, two of them arcs
}

TEST(Drawing, VariablesAndBindings) {
  Document d;
  d.begin("vars");
  const EntityId wall = d.create("variable", "wall_t");
  d.set(wall, "expression", std::string("230 mm"));
  const EntityId half = d.create("variable", "half");
  d.set(half, "expression", std::string("wall_t / 2"));
  const EntityId c = d.create("circle");
  d.setExpression(c, "radius", "half + 5");
  d.commit();
  EXPECT_EQ(num(d, half, "value"), 115);
  EXPECT_EQ(std::get<int64_t>(d.get(half)->props.at("length")), 1);
  EXPECT_EQ(num(d, c, "radius"), 120);

  // Changing a variable updates everything that depends on it, in one undo step.
  d.begin("thicker");
  d.set(wall, "expression", std::string("9\""));
  d.commit();
  EXPECT_NEAR(num(d, c, "radius"), 228.6 / 2 + 5, 1e-9);
  d.undo();
  EXPECT_EQ(num(d, c, "radius"), 120);
  d.redo();
  EXPECT_NEAR(num(d, c, "radius"), 119.3, 1e-9);

  // Bare numbers follow the document's units.
  d.begin("units");
  d.set(kDocumentEntity, "units", std::string("ft-in"));
  d.set(half, "expression", std::string("wall_t / 2 + 1"));  // + 1 inch
  d.commit();
  EXPECT_NEAR(num(d, c, "radius"), 228.6 / 2 + 25.4 + 5 * 25.4, 1e-9);

  // Cycles and unknown names are rejected with the chain; nothing changes.
  d.begin("cycle");
  d.set(wall, "expression", std::string("half * 2"));
  const std::string cycle = failure([&] { d.commit(); });
  EXPECT_NE(cycle.find("refer to each other"), std::string::npos) << cycle;
  EXPECT_NE(cycle.find("half"), std::string::npos);
  d.begin("remove");
  d.remove(half);
  EXPECT_NE(failure([&] { d.commit(); }).find("unknown variable 'half'"), std::string::npos);
  EXPECT_TRUE(d.get(half).has_value());

  // A typed value replaces the binding.
  d.begin("type");
  d.set(c, "radius", 7.0);
  d.commit();
  EXPECT_TRUE(d.get(c)->exprs.empty());
  d.begin("wall");
  d.set(wall, "expression", std::string("1 m"));
  d.commit();
  EXPECT_EQ(num(d, c, "radius"), 7);

  // Only number properties can be bound, and syntax is checked at once.
  d.begin("bad");
  EXPECT_THROW(d.setExpression(c, "centre", "1"), Error);
  EXPECT_THROW(d.setExpression(c, "radius", "1 +"), Error);
  EXPECT_THROW(d.setExpression(c, "nothing", "1"), Error);
  d.abort();
  // A dimension mismatch is reported against the property.
  d.begin("angle");
  d.setExpression(c, "radius", "30 deg");
  EXPECT_NE(failure([&] { d.commit(); }).find("radius = 30 deg"), std::string::npos);
}

TEST(Drawing, Schema2RoundTrip) {
  auto d = everything();
  const auto bytes = io::serialize(d->snapshotForSave());
  auto back = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(back->snapshot(), d->snapshot());
  EXPECT_EQ(back->get(d->list("circle")[0])->exprs.at("radius"), "wall_t / 2");
  EXPECT_EQ(num(*back, d->list("circle")[0], "radius"), 115);
  EXPECT_EQ(io::serialize(back->snapshotForSave()), bytes);  // deterministic
}

TEST(Drawing, Schema1FilesUpgrade) {
  // Written by M1 and never regenerated: the schema 1 compatibility file.
  std::ifstream f(AIOCAD_FIXTURES_DIR "/schema1_one_box.aiocad", std::ios::binary);
  ASSERT_TRUE(f) << "fixture missing";
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  auto d = io::deserialize(bytes.data(), bytes.size());
  // Its box is a part.
  ASSERT_EQ(d->list("body").size(), 1u);
  EXPECT_EQ(d->get(d->list("body")[0])->name, "Box 1");
  EXPECT_EQ(num(*d, d->list("extrude")[0], "length"), 40);
  EXPECT_EQ(num(*d, kDocumentEntity, "grid"), 10);
  EXPECT_EQ(std::get<int64_t>(d->get(kDocumentEntity)->props.at("dim_precision")), 2);
  EXPECT_EQ(std::get<std::string>(d->get(kDefaultLayer)->props.at("linetype")), "continuous");
  EXPECT_EQ(std::get<int64_t>(d->get(kDefaultLayer)->props.at("lineweight")), -3);
  EXPECT_FALSE(d->dirty());
}
