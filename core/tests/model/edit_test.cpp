// SPDX-License-Identifier: GPL-3.0-or-later
// Golden tests for document edits (document/edit.h): each is one undo step.
#include "document/edit.h"

#include <gtest/gtest.h>

#include <set>

#include "document/geometry.h"
#include "error.h"

using namespace aiocad;
using namespace aiocad::doc;
using geom2d::Affine;

namespace {

Point pt(const Document& d, EntityId id, const char* p) { return std::get<Point>(d.get(id)->props.at(p)); }
double num(const Document& d, EntityId id, const char* p) { return std::get<double>(d.get(id)->props.at(p)); }

void expectPoint(Point a, Point b, double tol = 1e-9) {
  EXPECT_NEAR(a.x, b.x, tol);
  EXPECT_NEAR(a.y, b.y, tol);
}

EntityId addLine(Document& d, Point a, Point b) {
  d.begin("line");
  const EntityId id = d.create("line");
  d.set(id, "start", a);
  d.set(id, "end", b);
  d.commit();
  return id;
}

EntityId addCircle(Document& d, Point c, double r) {
  d.begin("circle");
  const EntityId id = d.create("circle");
  d.set(id, "centre", c);
  d.set(id, "radius", r);
  d.commit();
  return id;
}

template <class F>
std::string failure(F f) {
  try {
    f();
  } catch (const Error& e) {
    return e.what();
  }
  return {};
}

}  // namespace

TEST(Edit, MoveCopyRotateScaleMirror) {
  Document d;
  const EntityId l = addLine(d, {0, 0}, {10, 0});
  const EntityId c = addCircle(d, {5, 5}, 2);

  edit::transform(d, {l, c}, Affine::translate({100, 50}), false, "Move");
  expectPoint(pt(d, l, "end"), {110, 50});
  expectPoint(pt(d, c, "centre"), {105, 55});
  EXPECT_EQ(d.undoLabel(), "Move");
  d.undo();
  expectPoint(pt(d, l, "end"), {10, 0});
  expectPoint(pt(d, c, "centre"), {5, 5});

  const auto copies = edit::transform(d, {l}, Affine::rotate(geom2d::kPi / 2), true, "Copy");
  ASSERT_EQ(copies.size(), 1u);
  EXPECT_NE(copies[0], l);
  expectPoint(pt(d, copies[0], "end"), {0, 10});
  expectPoint(pt(d, l, "end"), {10, 0});  // the original stays

  edit::transform(d, {c}, Affine::scale(3, 3, {5, 5}), false, "Scale");
  EXPECT_DOUBLE_EQ(num(d, c, "radius"), 6);
  EXPECT_THROW(edit::transform(d, {c}, Affine::scale(2, 1), false), Error);
  EXPECT_FALSE(d.inTransaction());

  // Mirroring an arc swaps its ends; mirrored text stays readable.
  d.begin("arc");
  const EntityId a = d.create("arc");  // 0° to 90°, radius 50, at the origin
  const EntityId t = d.create("text");
  d.set(t, "position", Point{10, 0});
  const EntityId ins = d.create("block", "door");
  const EntityId in = d.create("insert");
  d.set(in, "block", Ref{ins});
  d.set(in, "rotation", 30.0);
  d.commit();
  edit::transform(d, {a, t, in}, Affine::mirror({0, 0}, {0, 1}), false, "Mirror");  // about the Y axis
  EXPECT_NEAR(num(d, a, "start_angle"), 90, 1e-9);
  EXPECT_NEAR(num(d, a, "end_angle"), 180, 1e-9);
  expectPoint(pt(d, t, "position"), {-10, 0});
  EXPECT_NEAR(num(d, t, "rotation"), 0, 1e-9);
  // Mirror about Y: β = 180°, so rotation = 180 − 30 and scale_y flips.
  EXPECT_NEAR(num(d, in, "rotation"), 150, 1e-9);
  EXPECT_EQ(num(d, in, "scale_y"), -1);
  EXPECT_EQ(num(d, in, "scale_x"), 1);
  // Non-drawings can't be moved.
  EXPECT_THROW(edit::transform(d, {kDefaultLayer}, Affine::translate({1, 1}), false), Error);
}

TEST(Edit, TransformsKeepBindingsTheyDontChange) {
  Document d;
  d.begin("vars");
  const EntityId v = d.create("variable", "r");
  d.set(v, "expression", std::string("12 mm"));
  const EntityId c = d.create("circle");
  d.setExpression(c, "radius", "r");
  d.commit();
  edit::transform(d, {c}, Affine::translate({5, 0}), false);
  EXPECT_EQ(d.get(c)->exprs.at("radius"), "r");
  const auto cp = edit::transform(d, {c}, Affine::translate({50, 0}), true);
  EXPECT_EQ(d.get(cp[0])->exprs.at("radius"), "r");  // copies keep them too
  edit::transform(d, {c}, Affine::scale(2, 2), false);
  EXPECT_TRUE(d.get(c)->exprs.empty());  // the radius changed: the binding is gone
  EXPECT_EQ(num(d, c, "radius"), 24);
}

TEST(Edit, TrimReplacesAndSplits) {
  Document d;
  d.begin("layer");
  const EntityId walls = d.create("layer", "walls");
  d.commit();
  const EntityId l = addLine(d, {0, 0}, {100, 0});
  d.begin("style");
  d.set(l, "layer", Ref{walls});
  d.set(l, "colour", Colour{0xFF0000FF});
  d.commit();
  const EntityId c1 = addLine(d, {30, -10}, {30, 10});
  const EntityId c2 = addLine(d, {70, -10}, {70, 10});
  const size_t before = d.list("line").size();

  auto out = edit::trim(d, l, {c1, c2}, {50, 1});
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(out[0], l);
  expectPoint(pt(d, l, "end"), {30, 0});
  expectPoint(pt(d, out[1], "start"), {70, 0});
  EXPECT_EQ(d.get(out[1])->props.at("layer"), Value(Ref{walls}));
  EXPECT_EQ(d.get(out[1])->props.at("colour"), Value(Colour{0xFF0000FF}));
  EXPECT_EQ(d.list("line").size(), before + 1);
  d.undo();  // one step
  EXPECT_EQ(d.list("line").size(), before);
  expectPoint(pt(d, l, "end"), {100, 0});

  // All visible edges cut when none are given; a circle becomes an arc (a new entity).
  const EntityId c = addCircle(d, {0, 50}, 10);
  addLine(d, {-20, 50}, {20, 50});
  out = edit::trim(d, c, {}, {0, 60});
  ASSERT_EQ(out.size(), 1u);
  EXPECT_FALSE(d.get(c));
  EXPECT_EQ(d.get(out[0])->type, "arc");
  EXPECT_NEAR(num(d, out[0], "start_angle"), 180, 1e-9);
  // Hidden layers don't cut.
  d.begin("hide");
  d.set(walls, "visible", false);
  const EntityId hidden = d.create("line");
  d.set(hidden, "layer", Ref{walls});
  d.set(hidden, "start", Point{5, 190});
  d.set(hidden, "end", Point{5, 210});
  d.commit();
  // So nothing crosses this line, and the whole entity goes.
  const EntityId lone = addLine(d, {0, 200}, {10, 200});
  EXPECT_TRUE(edit::trim(d, lone, {}, {5, 200}).empty());
  EXPECT_FALSE(d.get(lone));
}

TEST(Edit, ExtendOffsetFillet) {
  Document d;
  const EntityId l = addLine(d, {0, 0}, {50, 0});
  const EntityId wall = addLine(d, {100, -50}, {100, 50});
  EXPECT_TRUE(edit::extend(d, l, {wall}, {45, 0}));
  expectPoint(pt(d, l, "end"), {100, 0});
  EXPECT_FALSE(edit::extend(d, l, {wall}, {2, 0}));  // nothing behind the start
  EXPECT_EQ(d.undoLabel(), "Extend");

  const EntityId c = addCircle(d, {0, 100}, 10);
  const EntityId o = edit::offset(d, c, 4, {0, 100});  // inside
  EXPECT_EQ(num(d, o, "radius"), 6);
  const EntityId o2 = edit::offset(d, c, 4, {30, 100});  // outside
  EXPECT_EQ(num(d, o2, "radius"), 14);
  EXPECT_THROW(edit::offset(d, c, 10, {0, 100}), Error);
  EXPECT_THROW(edit::offset(d, c, -1, {0, 100}), Error);

  d.begin("pl");
  const EntityId pl = d.create("polyline");
  d.set(pl, "vertices", Points{{0, 0, 0}, {100, 0, 0}, {100, 100, 0}, {0, 100, 0}});
  d.set(pl, "closed", true);
  d.set(pl, "width", 0.5);
  d.commit();
  const EntityId po = edit::offset(d, pl, 10, {50, 50});
  const Points v = std::get<Points>(d.get(po)->props.at("vertices"));
  ASSERT_EQ(v.size(), 4u);
  EXPECT_NEAR(v[0].x, 10, 1e-9);
  EXPECT_EQ(num(d, po, "width"), 0.5);

  // Fillet two lines of an L: both shorten, a new arc joins them.
  const EntityId h = addLine(d, {0, 300}, {100, 300});
  const EntityId vv = addLine(d, {0, 300}, {0, 400});
  const EntityId arc = edit::fillet(d, h, {50, 300}, vv, {0, 350}, 10);
  ASSERT_NE(arc, kNoEntity);
  expectPoint(pt(d, arc, "centre"), {10, 310});
  expectPoint(pt(d, h, "start"), {10, 300});
  expectPoint(pt(d, vv, "start"), {0, 310});
  d.undo();
  EXPECT_FALSE(d.get(arc));
  expectPoint(pt(d, h, "start"), {0, 300});
  EXPECT_THROW(edit::fillet(d, h, {50, 300}, pl, {0, 50}, 5), Error);  // a line with a polyline isn't

  // An offset that comes apart: both parts, in one undo step.
  d.begin("rooms");
  const EntityId rooms = d.create("polyline");
  d.set(rooms, "vertices", Points{{0, 0, 0}, {50, 0, 0}, {50, 20, 0}, {100, 20, 0}, {100, 0, 0}, {150, 0, 0},
                                  {150, 50, 0}, {100, 50, 0}, {100, 30, 0}, {50, 30, 0}, {50, 50, 0}, {0, 50, 0}});
  d.set(rooms, "closed", true);
  d.commit();
  const size_t before = d.list("polyline").size();
  EXPECT_TRUE(d.get(edit::offset(d, rooms, 6, {25, 25})));
  EXPECT_EQ(d.list("polyline").size(), before + 2);
  d.undo();
  EXPECT_EQ(d.list("polyline").size(), before);
}

TEST(Edit, LockedLayersRefuseEdits) {
  Document d;
  d.begin("layer");
  const EntityId lk = d.create("layer", "frozen");
  d.commit();
  const EntityId l = addLine(d, {0, 0}, {10, 0});
  d.begin("v");
  const EntityId var = d.create("variable", "r");
  d.set(var, "expression", std::string("5"));
  const EntityId c = d.create("circle");
  d.set(c, "layer", Ref{lk});
  d.setExpression(c, "radius", "r");
  d.set(l, "layer", Ref{lk});
  d.commit();
  d.begin("lock");
  d.set(lk, "locked", true);
  d.commit();

  const std::string why = failure([&] { edit::transform(d, {l}, Affine::translate({1, 0}), false); });
  EXPECT_NE(why.find("locked layer 'frozen'"), std::string::npos) << why;
  expectPoint(pt(d, l, "end"), {10, 0});
  d.begin("rm");
  d.remove(l);
  EXPECT_NE(failure([&] { d.commit(); }).find("locked"), std::string::npos);
  // Variables still drive bound properties on locked layers.
  d.begin("r");
  d.set(var, "expression", std::string("7"));
  d.commit();
  EXPECT_EQ(num(d, c, "radius"), 7);
  // Unlocking and editing in one step is allowed; so is creating on a locked layer.
  d.begin("unlock+edit");
  d.set(lk, "locked", false);
  d.set(l, "end", Point{20, 0});
  d.commit();
  expectPoint(pt(d, l, "end"), {20, 0});
}

// Plan objects (M3): a wall takes its openings along; a copy gets its own; a mirror swaps sides.
TEST(Edit, PlanObjectsMoveWithTheirOpenings) {
  Document d;
  d.begin("plan");
  const EntityId w = d.create("wall");
  d.set(w, "start", Point{0, 0});
  d.set(w, "end", Point{4000, 0});
  d.set(w, "justification", std::string("left"));
  const EntityId o = d.create("opening");
  d.set(o, "wall", Ref{w});
  d.set(o, "offset", 1000.0);
  const EntityId c = d.create("column");
  d.set(c, "centre", Point{0, 0});
  d.commit();

  // An opening alone is refused: it stays on its wall.
  EXPECT_NE(failure([&] { edit::transform(d, {o}, Affine::translate({0, 100}), false, "Move"); }), "");

  edit::transform(d, {w, c}, Affine::translate({100, 200}), false, "Move");
  expectPoint(pt(d, w, "end"), {4100, 200});
  expectPoint(pt(d, c, "centre"), {100, 200});
  EXPECT_DOUBLE_EQ(num(d, o, "offset"), 1000);

  const auto copied = edit::transform(d, {w}, Affine::translate({0, 5000}), true, "Copy");
  ASSERT_EQ(copied.size(), 2u);  // the wall and its opening
  const EntityId w2 = copied[0], o2 = copied[1];
  EXPECT_EQ(d.get(w2)->type, "wall");
  EXPECT_EQ(d.get(o2)->type, "opening");
  EXPECT_EQ(std::get<Ref>(d.get(o2)->props.at("wall")).id, w2);
  EXPECT_EQ(std::get<Ref>(d.get(o)->props.at("wall")).id, w);
  expectPoint(pt(d, w2, "start"), {100, 5200});

  // Mirror in the x axis: the wall's left side becomes its right; the door opens the other way.
  edit::transform(d, {w2}, Affine::mirror({0, 0}, {1, 0}), false, "Mirror");
  EXPECT_EQ(std::get<std::string>(d.get(w2)->props.at("justification")), "right");
  EXPECT_EQ(std::get<std::string>(d.get(o2)->props.at("side")), "right");

  // Scale: plan sizes scale, heights don't.
  edit::transform(d, {w}, Affine::scale(2, 2, {100, 200}), false, "Scale");
  EXPECT_DOUBLE_EQ(num(d, w, "thickness"), 460);
  EXPECT_DOUBLE_EQ(num(d, w, "height"), 3000);
  EXPECT_DOUBLE_EQ(num(d, o, "offset"), 2000);
  EXPECT_DOUBLE_EQ(num(d, o, "width"), 1800);
  EXPECT_DOUBLE_EQ(num(d, o, "height"), 2100);

  // Each edit was one undo step.
  d.undo();
  EXPECT_DOUBLE_EQ(num(d, w, "thickness"), 230);
}

TEST(Edit, GroupsFollowTheirObjects) {
  Document d;
  const EntityId a = addLine(d, {0, 0}, {10, 0}), b = addLine(d, {0, 5}, {10, 5}), c = addCircle(d, {5, 0}, 1);
  const auto group = [&](Refs m, const char* name) {
    d.begin("group");
    const EntityId g = d.create("group", name);
    d.set(g, "members", std::move(m));
    d.commit();
    return g;
  };
  const auto members = [&](EntityId g) { return std::get<Refs>(d.get(g)->props.at("members")); };
  const EntityId g = group({a, b}, "Rails");
  // A copy of it all is a group; a copy of a part isn't.
  const auto copies = edit::transform(d, {a, b, c}, Affine::translate({0, 20}), true, "Copy");
  ASSERT_EQ(d.list("group").size(), 2u);
  const EntityId g2 = d.list("group")[1];
  EXPECT_EQ(members(g2), (Refs{copies[0], copies[1]}));
  EXPECT_EQ(d.get(g2)->name, "Rails");
  edit::transform(d, {a, c}, Affine::translate({0, 40}), true, "Copy");
  EXPECT_EQ(d.list("group").size(), 2u);
  // What trimming makes of a line stays in its group.
  const auto pieces = edit::trim(d, a, {c}, {5, 0}, "Trim");
  ASSERT_EQ(pieces.size(), 2u);
  EXPECT_EQ(members(g), (Refs{a, b, pieces[1]}));
  // An object is in one group: the last one made.
  const EntityId g3 = group({b, c}, "Other");
  EXPECT_EQ(members(g), (Refs{a, pieces[1]}));
  EXPECT_EQ(members(g3), (Refs{b, c}));
  const EntityId g4 = group({a, pieces[1], b}, "All");
  EXPECT_FALSE(d.get(g));
  EXPECT_FALSE(d.get(g3));  // left with one
  EXPECT_EQ(members(g4).size(), 3u);
  d.undo();
  EXPECT_EQ(members(g3), (Refs{b, c}));
}

TEST(Edit, ChamferBreakJoin) {
  Document d;
  d.begin("layer");
  const EntityId lay = d.create("layer", "Outline");
  d.commit();
  const EntityId h = addLine(d, {0, 0}, {100, 0}), v = addLine(d, {0, 0}, {0, 100});
  d.begin("look");
  d.set(h, "layer", Ref{lay});
  d.set(v, "layer", Ref{lay});
  d.set(h, "linetype", std::string("DASHED"));
  d.commit();
  const EntityId edge = edit::chamfer(d, h, {50, 0}, v, {0, 50}, 10, 20);
  ASSERT_NE(edge, kNoEntity);
  EXPECT_EQ(d.undoLabel(), "Chamfer");
  expectPoint(pt(d, edge, "start"), {10, 0});
  expectPoint(pt(d, edge, "end"), {0, 20});
  EXPECT_EQ(std::get<Ref>(d.get(edge)->props.at("layer")).id, lay);
  EXPECT_THROW(edit::chamfer(d, h, {50, 0}, addCircle(d, {0, 0}, 5), {5, 0}, 1, 1), Error);
  // The three lines become one polyline, which looks like the first; breaking and joining it keeps the id.
  const auto joined = edit::join(d, {v, edge, h});
  ASSERT_EQ(joined.objects.size(), 1u);
  EXPECT_EQ(joined.left, 0u);
  EXPECT_EQ(d.undoLabel(), "Join");
  const EntityId pl = joined.objects[0];
  EXPECT_EQ(d.get(pl)->type, "polyline");
  for (EntityId id : {v, edge, h}) EXPECT_FALSE(d.get(id));
  EXPECT_EQ(std::get<Points>(d.get(pl)->props.at("vertices")).size(), 4u);
  d.begin("width");
  d.set(pl, "width", 2.0);
  d.commit();
  const auto parts = edit::breakAt(d, pl, {50, 0}, {60, 0});
  ASSERT_EQ(parts.size(), 2u);
  EXPECT_EQ(parts[0], pl);
  EXPECT_EQ(num(d, parts[1], "width"), 2);
  EXPECT_EQ(d.undoLabel(), "Break");
  d.undo();
  EXPECT_FALSE(d.get(parts[1]));
  // Corners of a polyline: one, and all of them.
  EXPECT_EQ(edit::chamfer(d, pl, {0, 60}, pl, {80, 0}, 0, 0), kNoEntity);  // sharp again
  EXPECT_EQ(std::get<Points>(d.get(pl)->props.at("vertices")).size(), 3u);
  EXPECT_EQ(edit::chamferAll(d, pl, 5, 5), (std::pair<size_t, size_t>{1, 0}));
  EXPECT_THROW(edit::chamferAll(d, pl, 500, 5), Error);

  // Lines in line: the first keeps its id, over the gap. Two groups of touching objects at once; the rest stays.
  const EntityId p = addLine(d, {0, 500}, {10, 500}), q = addLine(d, {40, 500}, {30, 500}), lone = addLine(d, {900, 900}, {950, 950});
  EXPECT_EQ(edit::join(d, {p, q}).objects, (std::vector<EntityId>{p}));
  expectPoint(pt(d, p, "end"), {40, 500});
  EXPECT_FALSE(d.get(q));
  EXPECT_THROW(edit::join(d, {p, lone}), Error);
  EXPECT_THROW(edit::join(d, {p, p}), Error);
  const EntityId a1 = addLine(d, {0, 600}, {10, 600}), a2 = addLine(d, {10, 600}, {10, 610}), b1 = addLine(d, {0, 700}, {10, 700}),
                 b2 = addLine(d, {10, 700}, {10, 710}), ring = addCircle(d, {0, 0}, 3);
  const auto both = edit::join(d, {a1, b1, ring, lone, b2, a2});
  EXPECT_EQ(both.objects.size(), 2u);
  EXPECT_EQ(both.left, 2u);
  EXPECT_TRUE(d.get(ring));
  // Halves of a circle are a circle.
  const auto half = edit::breakAt(d, ring, {3, 0}, {-3, 0});
  ASSERT_EQ(half.size(), 1u);
  EXPECT_EQ(d.get(half[0])->type, "arc");
  d.begin("other half");
  const EntityId other = d.create("arc");
  for (const char* k : {"centre", "radius"}) d.set(other, k, d.getPending(half[0])->props.at(k));
  d.set(other, "start_angle", 0.0);
  d.set(other, "end_angle", 180.0);
  d.commit();
  const auto whole = edit::join(d, {half[0], other});
  EXPECT_EQ(d.get(whole.objects[0])->type, "circle");
}

TEST(Edit, JoinedObjectsStayInTheGroup) {
  Document d;
  const EntityId a = addLine(d, {0, 0}, {10, 0}), b = addLine(d, {10, 0}, {10, 10}), c = addCircle(d, {0, 0}, 1);
  d.begin("group");
  const EntityId g = d.create("group");
  d.set(g, "members", Refs{a, b, c});
  d.commit();
  const EntityId pl = edit::join(d, {a, b}).objects.at(0);
  const Refs m = std::get<Refs>(d.get(g)->props.at("members"));
  EXPECT_EQ(std::set<EntityId>(m.begin(), m.end()), (std::set<EntityId>{pl, c}));
}

TEST(Edit, Array) {
  Document d;
  d.begin("plan");
  const EntityId w = d.create("wall");
  d.set(w, "end", Point{4000, 0});
  const EntityId o = d.create("opening");
  d.set(o, "wall", Ref{w});
  const EntityId c = d.create("circle");
  const EntityId g = d.create("group");
  d.set(g, "members", Refs{w, c});
  d.commit();
  std::vector<Affine> maps;
  for (int i = 1; i < 4; ++i) maps.push_back(Affine::translate({0, 5000.0 * i}));
  const auto out = edit::array(d, {w, c}, maps);
  EXPECT_EQ(out.size(), 9u);
  EXPECT_EQ(d.list("wall").size(), 4u);
  EXPECT_EQ(d.list("group").size(), 4u);
  std::set<EntityId> walls;
  for (EntityId id : d.list("opening")) walls.insert(std::get<Ref>(d.get(id)->props.at("wall")).id);
  EXPECT_EQ(walls.size(), 4u);
  EXPECT_EQ(d.undoLabel(), "Array");
  d.undo();
  EXPECT_EQ(d.list("wall").size(), 1u);
  EXPECT_THROW(edit::array(d, {w}, {}), Error);
  EXPECT_THROW(edit::array(d, {w, c}, std::vector<Affine>(5001, Affine::translate({1, 0}))), Error);
}

TEST(Edit, MatchProperties) {
  Document d;
  const EntityId l = addLine(d, {0, 0}, {10, 0}), c = addCircle(d, {0, 0}, 5);
  d.begin("look");
  const EntityId lay = d.create("layer", "Red"), var = d.create("variable", "h");
  d.set(var, "expression", std::string("7"));
  d.set(l, "layer", Ref{lay});
  d.set(l, "lineweight", int64_t{50});
  const EntityId t = d.create("text"), t2 = d.create("text"), t3 = d.create("text");
  d.set(t, "height", 10.0);
  d.set(t, "text", std::string("one"));
  d.setExpression(t3, "height", "h");
  d.commit();
  EXPECT_EQ(edit::match(d, l, {c, l, var}), 1u);
  EXPECT_EQ(d.undoLabel(), "Match properties");
  EXPECT_EQ(std::get<Ref>(d.get(c)->props.at("layer")).id, lay);
  EXPECT_EQ(std::get<int64_t>(d.get(c)->props.at("lineweight")), 50);
  EXPECT_EQ(num(d, c, "radius"), 5);
  EXPECT_EQ(edit::match(d, l, {c}), 0u);
  EXPECT_EQ(edit::match(d, t, {t2, t3, c}), 2u);  // the circle gets the layer back; t3 looks the same already
  EXPECT_EQ(num(d, t2, "height"), 10);
  EXPECT_EQ(std::get<std::string>(d.get(t2)->props.at("text")), "Text");
  EXPECT_EQ(num(d, t3, "height"), 7);
  EXPECT_THROW(edit::match(d, var, {c}), Error);
}
