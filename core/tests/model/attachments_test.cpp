// SPDX-License-Identifier: GPL-3.0-or-later
// What editing tools do with constraints and attached dimensions: the table in docs/plans/M4.md.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

#include "document/attachments.h"
#include "document/edit.h"
#include "document/measure.h"
#include "rules.h"

using namespace aiocad;
using namespace aiocad::testing;
using geom2d::Affine;

namespace {

// How many constraints of a kind there are ("" for all).
size_t count(const Drawing& d, const std::string& kind = {}) {
  size_t n = 0;
  for (EntityId id : d.d.list("constraint")) n += kind.empty() || std::get<std::string>(d.d.get(id)->props.at("kind")) == kind;
  return n;
}
const Anchors anchors(const Drawing& d, EntityId id) { return std::get<Anchors>(d.d.get(id)->props.at("anchors")); }
bool driving(const Drawing& d, EntityId id) { return std::get<bool>(d.d.get(id)->props.at("driving")); }
void expectAt(const Drawing& d, EntityId id, const char* part, Vec2 want) {
  const Vec2 is = d.at(id, part);
  EXPECT_NEAR(is.x, want.x, 1e-7) << "#" << id << " " << part;
  EXPECT_NEAR(is.y, want.y, 1e-7) << "#" << id << " " << part;
}
std::vector<EntityId> all(const Box& b) { return {b.bottom, b.right, b.top, b.left, b.width, b.height}; }
Points vertices(const Drawing& d, EntityId id) { return std::get<Points>(d.d.get(id)->props.at("vertices")); }

}  // namespace

TEST(Attachments, ACopyHasItsOwnConstraints) {
  Box b;
  b.edit([&] { b.d.setExpression(b.width, "length", "100 + 20"); });
  const auto copy = edit::transform(b.d, all(b), Affine::translate({200, 50}), true);
  ASSERT_EQ(copy.size(), 6u);
  EXPECT_EQ(count(b), 18u);
  EXPECT_EQ(anchors(b, copy[4]), (Anchors{{copy[0], ""}}));
  EXPECT_TRUE(driving(b, copy[4]));
  EXPECT_EQ(b.d.get(copy[4])->exprs.at("length"), "100 + 20");
  expectAt(b, copy[1], "end", {320, 130});
  b.check();
  b.set(copy[4], "length", 60.0);
  expectAt(b, copy[1], "end", {260, 130});
  expectAt(b, b.right, "end", {120, 80});
  b.check();
  b.d.undo();
  b.d.undo();
  EXPECT_EQ(count(b), 9u);
}

TEST(Attachments, PartOfASelectionCopiesOnlyWhatIsInside) {
  Box b;
  const auto copy = edit::transform(b.d, {b.bottom, b.right}, Affine::translate({200, 0}), true);
  EXPECT_EQ(count(b), 9u + 4u);  // one corner, horizontal, vertical, fixed
  EXPECT_EQ(b.d.list("dimension").size(), 2u);
  // A dimension copied without what it measures is just a dimension.
  const auto loose = edit::transform(b.d, {b.width}, Affine::translate({0, -20}), true);
  EXPECT_FALSE(driving(b, loose[0]));
  EXPECT_TRUE(anchors(b, loose[0]).empty());
  b.check();
}

TEST(Attachments, TurnedCopies) {
  Box b;
  const auto quarter = edit::transform(b.d, all(b), Affine::rotate(geom2d::kPi / 2, {-50, 0}), true);
  EXPECT_EQ(count(b, "horizontal"), 4u);
  EXPECT_EQ(count(b, "vertical"), 4u);
  EXPECT_TRUE(driving(b, quarter[4]));
  EXPECT_EQ(b.num(quarter[4], "rotation"), 90);
  b.check();
  b.set(quarter[4], "length", 150.0);
  EXPECT_NEAR(geom2d::norm(b.at(quarter[0], "end") - b.at(quarter[0], "start")), 150, 1e-7);
  b.check();

  Box c;
  const auto turned = edit::transform(c.d, all(c), Affine::rotate(0.5, {-50, 0}), true);
  EXPECT_EQ(count(c, "horizontal"), 2u);
  EXPECT_EQ(count(c, "vertical"), 2u);
  EXPECT_EQ(count(c, "coincident"), 8u);
  EXPECT_FALSE(driving(c, turned[4]));  // no longer a horizontal length
  EXPECT_EQ(anchors(c, turned[4]).size(), 1u);
  c.check();
}

TEST(Attachments, AMirroredCopy) {
  Box b;
  const auto m = edit::transform(b.d, all(b), Affine::mirror({150, 0}, {150, 1}), true);
  EXPECT_EQ(count(b, "horizontal"), 4u);
  b.set(m[4], "length", 90.0);
  expectAt(b, m[0], "start", {300, 0});  // fixed there
  expectAt(b, m[0], "end", {210, 0});
  b.check();
}

TEST(Attachments, ScalingScalesDrivingLengths) {
  Box b;
  edit::transform(b.d, {b.bottom, b.right, b.top, b.left}, Affine::scale(2, 2), false);
  EXPECT_EQ(b.num(b.width, "length"), 240);
  EXPECT_EQ(b.num(b.height, "length"), 160);
  expectAt(b, b.top, "start", {240, 160});
  b.check();

  b.edit([&] { b.d.setExpression(b.height, "length", "4 * 40"); });
  const auto r = refusal(b, [&] { edit::transform(b.d, {b.bottom, b.right, b.top, b.left}, Affine::scale(2, 2), false); });
  EXPECT_EQ(r.kind, ErrorKind::Conflict);
  EXPECT_EQ(r.rules, (std::vector<EntityId>{b.height}));
  EXPECT_NE(r.what.find("4 * 40"), std::string::npos) << r.what;
}

TEST(Attachments, TrimmingAnEnd) {
  Drawing d;
  const EntityId l = d.line({0, 0}, {100, 0}), up = d.line({0, 0}, {0, 50}), far = d.line({100, 0}, {100, 50});
  const EntityId cut = d.line({60, -10}, {60, 10});
  const EntityId near = d.rule("coincident", {{l, "start"}, {up, "start"}});
  d.rule("coincident", {{l, "end"}, {far, "start"}});
  const EntityId level = d.rule("horizontal", {{l, ""}});
  const EntityId along = d.rule("perpendicular", {{l, ""}, {far, ""}});
  const EntityId len = d.dim("aligned", {{l, ""}}, 100);
  const auto out = edit::trim(d.d, l, {cut}, {80, 0});
  EXPECT_EQ(out, (std::vector<EntityId>{l}));
  expectAt(d, l, "start", {0, 0});
  expectAt(d, l, "end", {60, 0});
  expectAt(d, far, "start", {100, 0});
  EXPECT_EQ(d.d.list("constraint"), (std::vector<EntityId>{near, level, along}));
  EXPECT_EQ(d.d.lostRules(), 2u);
  // The length wasn't kept, so it now only shows.
  EXPECT_FALSE(driving(d, len));
  EXPECT_NEAR(measure(*d.d.get(len)), 60, 1e-9);
  d.check();
  d.d.undo();
  EXPECT_EQ(count(d), 4u);
  EXPECT_TRUE(driving(d, len));
}

TEST(Attachments, TrimmingTheMiddle) {
  Drawing d;
  const EntityId l = d.line({0, 0}, {100, 0}), far = d.line({100, 0}, {100, 50});
  const EntityId a = d.line({40, -10}, {40, 10}), b = d.line({60, -10}, {60, 10});
  const EntityId joint = d.rule("coincident", {{l, "end"}, {far, "start"}});
  d.rule("horizontal", {{l, ""}});
  const auto out = edit::trim(d.d, l, {a, b}, {50, 0});
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(anchors(d, joint), (Anchors{{out[1], "end"}, {far, "start"}}));
  EXPECT_EQ(count(d, "horizontal"), 2u);
  EXPECT_EQ(d.d.lostRules(), 0u);
  d.check();
}

TEST(Attachments, ACircleTrimmedToAnArcKeepsItsRules) {
  Drawing d;
  const EntityId c = d.circle({0, 0}, 50), inner = d.circle({0, 0}, 20), cut = d.line({0, -80}, {0, 80});
  const EntityId same = d.rule("concentric", {{c, ""}, {inner, ""}});
  const EntityId r = d.dim("radial", {{c, ""}}, 50, {{0, 0, 0}, {50, 0, 0}, {60, 0, 0}});
  const auto out = edit::trim(d.d, c, {cut}, {-50, 0});
  ASSERT_EQ(out.size(), 1u);
  EXPECT_NE(out[0], c);
  EXPECT_EQ(anchors(d, same)[0], (Anchor{out[0], ""}));
  EXPECT_EQ(anchors(d, r), (Anchors{{out[0], ""}}));
  EXPECT_TRUE(driving(d, r));
  d.set(r, "length", 60.0);
  EXPECT_NEAR(d.num(out[0], "radius"), 60, 1e-7);
  d.check();
}

TEST(Attachments, ATrimmedPolylineIsRenumbered) {
  Drawing d;
  const EntityId p = d.polyline({{0, 0, 0}, {100, 0, 0}, {100, 60, 0}, {0, 60, 0}}, true);
  const EntityId cut = d.line({40, -10}, {40, 10}), cut2 = d.line({60, -10}, {60, 10}), at = d.line({0, 60}, {-40, 90});
  const EntityId corner = d.rule("coincident", {{p, "v3"}, {at, "start"}});
  const EntityId side = d.rule("vertical", {{p, "s1"}});
  d.rule("horizontal", {{p, "s0"}});
  const auto out = edit::trim(d.d, p, {cut, cut2}, {50, 0});
  ASSERT_EQ(out.size(), 1u);
  const Points v = vertices(d, p);
  ASSERT_EQ(v.size(), 6u);
  const auto vertex = [&](const Anchor& a) { return *anchorPoint(*d.d.get(a.id), *parsePart(a.part)); };
  EXPECT_NEAR(geom2d::norm(vertex(anchors(d, corner)[0]) - Vec2{0, 60}), 0, 1e-9);
  const auto s = std::get<geom2d::Line>(*anchorCurve(*d.d.get(p), *parsePart(anchors(d, side)[0].part)));
  EXPECT_NEAR(s.a.x, 100, 1e-9);
  EXPECT_NEAR(s.b.x, 100, 1e-9);
  EXPECT_EQ(count(d), 3u);
  d.check();
}

TEST(Attachments, Extending) {
  Drawing d;
  const EntityId l = d.line({0, 0}, {60, 0}), p = d.line({60, 0}, {60, 40}), wall = d.line({100, -50}, {100, 50});
  d.rule("coincident", {{l, "end"}, {p, "start"}});
  const EntityId square = d.rule("perpendicular", {{l, ""}, {p, ""}});
  const EntityId len = d.dim("linear", {{l, ""}}, 60);
  EXPECT_TRUE(edit::extend(d.d, l, {wall}, {55, 0}));
  expectAt(d, l, "end", {100, 0});
  EXPECT_EQ(d.d.list("constraint"), (std::vector<EntityId>{square}));
  EXPECT_FALSE(driving(d, len));
  EXPECT_NEAR(measure(*d.d.get(len)), 100, 1e-9);
  EXPECT_EQ(d.d.lostRules(), 2u);
  d.check();
}

TEST(Attachments, AFilletStaysTangent) {
  Box b;
  const EntityId arc = edit::fillet(b.d, b.bottom, {60, 0}, b.right, {120, 40}, 10);
  ASSERT_NE(arc, kNoEntity);
  EXPECT_EQ(count(b, "tangent"), 2u);
  EXPECT_EQ(count(b, "coincident"), 5u);  // three corners, and both ends of the arc
  EXPECT_FALSE(driving(b, b.width));      // the bottom line got shorter
  expectAt(b, b.bottom, "end", {110, 0});
  b.check();
  const EntityId top = b.dim("linear", {{b.top, ""}}, 120, {{120, 80, 0}, {0, 80, 0}, {60, 95, 0}});
  b.dim("radial", {{arc, ""}}, 10, {{110, 10, 0}, {120, 10, 0}, {130, 10, 0}});
  b.set(top, "length", 200.0);
  expectAt(b, b.right, "end", {200, 80});
  expectAt(b, b.bottom, "end", {190, 0});
  EXPECT_NEAR(b.num(arc, "radius"), 10, 1e-7);
  b.check();
}

TEST(Attachments, FilletsWithACircleAndWithoutRadius) {
  Drawing d;
  const EntityId l = d.line({-100, 0}, {100, 0}), c = d.circle({0, 60}, 30);
  d.rule("horizontal", {{l, ""}});
  const EntityId arc = edit::fillet(d.d, l, {-90, 0}, c, {30, 60}, 25);
  ASSERT_NE(arc, kNoEntity);
  EXPECT_EQ(count(d, "tangent"), 2u);
  EXPECT_EQ(count(d, "point_on_curve"), 1u);
  d.check();
  d.dim("radial", {{c, ""}}, 35, {{0, 60, 0}, {30, 60, 0}, {40, 60, 0}});
  d.check();

  Drawing e;
  const EntityId p = e.line({0, 0}, {50, 0}), q = e.line({70, 20}, {70, 90});
  e.rule("horizontal", {{p, ""}});
  EXPECT_EQ(edit::fillet(e.d, p, {10, 0}, q, {70, 60}, 0), kNoEntity);
  EXPECT_EQ(count(e, "coincident"), 1u);
  expectAt(e, p, "end", {70, 0});
  e.check();

  // Without constraints, a fillet adds none.
  Drawing f;
  const EntityId s = f.line({0, 0}, {50, 0}), t = f.line({50, 0}, {50, 50});
  edit::fillet(f.d, s, {10, 0}, t, {50, 40}, 5);
  EXPECT_EQ(count(f), 0u);
}

TEST(Attachments, AnOffsetHasNone) {
  Box b;
  const EntityId o = edit::offset(b.d, b.bottom, 10, {60, -50});
  EXPECT_EQ(count(b), 9u);
  b.edit([&] { EXPECT_FALSE(edit::constrained(b.d, o)); });
}

TEST(Attachments, ExplodingAConstrainedPolyline) {
  Drawing d;
  // A slot: two lines and two arcs, one of them bulging the other way.
  const EntityId p = d.polyline({{0, 0, 0}, {100, 0, 1}, {100, 40, 0}, {0, 40, -0.5}}, true);
  const EntityId side = d.rule("horizontal", {{p, "s0"}});
  const EntityId fixed = d.rule("fixed", {{p, "v0"}});
  const EntityId len = d.dim("aligned", {{p, "s2"}}, 100);
  const auto before = geom2d::segments(toPolyline(*d.d.get(p)));
  const auto out = edit::explode(d.d, {p});
  ASSERT_EQ(out.size(), 4u);
  EXPECT_FALSE(d.d.get(p));
  EXPECT_EQ(d.d.lostRules(), 0u);
  EXPECT_EQ(count(d, "coincident"), 4u);
  EXPECT_EQ(anchors(d, side), (Anchors{{out[0], ""}}));
  EXPECT_EQ(anchors(d, fixed), (Anchors{{out[0], "start"}}));
  EXPECT_EQ(anchors(d, len), (Anchors{{out[2], ""}}));
  for (size_t i = 0; i < 4; ++i) {
    const auto c = toCurve(*d.d.get(out[i]));
    EXPECT_NEAR(geom2d::norm(geom2d::midpoint(c) - geom2d::midpoint(before[i].curve)), 0, 1e-9) << i;
  }
  d.check();
  d.set(len, "length", 130.0);
  EXPECT_NEAR(geom2d::norm(d.at(out[2], "end") - d.at(out[2], "start")), 130, 1e-7);
  d.check();

  // An unconstrained one gives plain lines; an open one isn't closed.
  Drawing e;
  const EntityId q = e.polyline({{0, 0, 0}, {10, 0, 0}, {10, 0, 0}, {10, 20, 0}}, false);
  EXPECT_EQ(edit::explode(e.d, {q}).size(), 2u);
  EXPECT_EQ(count(e), 0u);
  EXPECT_THROW(edit::explode(e.d, {e.circle({0, 0}, 5)}), Error);
}

TEST(Attachments, ExplodingABlock) {
  Drawing d;
  EntityId block = 0, insert = 0, layer = 0;
  d.edit([&] {
    layer = d.d.create("layer", "Furniture");
    block = d.d.create("block", "Chair");
    d.d.set(block, "base", Point{10, 0});
    const EntityId l = d.d.create("line");
    d.d.set(l, "start", Point{10, 0});
    d.d.set(l, "end", Point{30, 0});
    d.d.set(l, "owner", Ref{block});
    const EntityId c = d.d.create("circle");
    d.d.set(c, "centre", Point{20, 10});
    d.d.set(c, "radius", 4.0);
    d.d.set(c, "colour", Colour{0x112233FF});
    d.d.set(c, "owner", Ref{block});
    insert = d.d.create("insert");
    d.d.set(insert, "block", Ref{block});
    d.d.set(insert, "position", Point{100, 100});
    d.d.set(insert, "rotation", 90.0);
    d.d.set(insert, "scale_x", 2.0);
    d.d.set(insert, "scale_y", 2.0);
    d.d.set(insert, "layer", Ref{layer});
    d.d.set(insert, "colour", Colour{0xAA0000FF});
  });
  const auto out = edit::explode(d.d, {insert});
  ASSERT_EQ(out.size(), 2u);
  EXPECT_FALSE(d.d.get(insert));
  expectAt(d, out[0], "start", {100, 100});
  expectAt(d, out[0], "end", {100, 140});
  expectAt(d, out[1], "centre", {80, 120});
  EXPECT_NEAR(d.num(out[1], "radius"), 8, 1e-12);
  EXPECT_EQ(std::get<Ref>(d.d.get(out[0])->props.at("layer")).id, layer);
  EXPECT_EQ(std::get<Colour>(d.d.get(out[0])->props.at("colour")).rgba, 0xAA0000FFu);
  EXPECT_EQ(std::get<Colour>(d.d.get(out[1])->props.at("colour")).rgba, 0x112233FFu);
  d.d.undo();
  d.set(insert, "scale_y", 3.0);
  EXPECT_THROW(edit::explode(d.d, {insert}), Error);
}

TEST(Attachments, AddingAndRemovingVertices) {
  Drawing d;
  const EntityId p = d.polyline({{0, 0, 0}, {100, 0, 0}, {100, 60, 0.5}, {0, 60, 0}}, true);
  const EntityId side = d.rule("vertical", {{p, "s1"}}), corner = d.rule("fixed", {{p, "v3"}});
  const EntityId len = d.dim("linear", {{p, "s0"}}, 100);
  EXPECT_EQ(edit::insertVertex(d.d, p, {40, -3}), 1u);
  EXPECT_EQ(vertices(d, p)[1], (PointW{40, 0, 0}));
  EXPECT_EQ(anchors(d, side), (Anchors{{p, "s2"}}));
  EXPECT_EQ(anchors(d, corner), (Anchors{{p, "v4"}}));
  EXPECT_FALSE(driving(d, len));  // that side is shorter now
  d.check();
  // On an arc: the shape doesn't change.
  const auto area = [&] {
    double a = 0;
    for (const auto& s : geom2d::segments(toPolyline(*d.d.get(p)))) a += geom2d::length(s.curve);
    return a;
  };
  const double around = area();
  const auto arc = *anchorCurve(*d.d.get(p), {PartKind::Segment, 3});
  EXPECT_EQ(edit::insertVertex(d.d, p, pointOf(geom2d::pointAt(arc, geom2d::range(arc).t0 + 0.4))), 4u);
  EXPECT_NEAR(area(), around, 1e-9);
  EXPECT_EQ(anchors(d, corner), (Anchors{{p, "v5"}}));
  EXPECT_THROW(edit::insertVertex(d.d, p, {100, 0}), Error);  // there already

  edit::removeVertex(d.d, p, 1);
  EXPECT_EQ(anchors(d, side), (Anchors{{p, "s1"}}));
  EXPECT_EQ(anchors(d, corner), (Anchors{{p, "v4"}}));
  EXPECT_EQ(d.d.lostRules(), 0u);
  edit::removeVertex(d.d, p, 1);
  EXPECT_TRUE(d.d.get(corner));
  EXPECT_FALSE(d.d.get(side));
  EXPECT_EQ(d.d.lostRules(), 1u);
  edit::removeVertex(d.d, p, 0);
  EXPECT_EQ(vertices(d, p).size(), 3u);
  EXPECT_THROW(edit::removeVertex(d.d, p, 0), Error);
  d.check();
}

TEST(Attachments, DeletingCountsWhatWentWithIt) {
  Box b;
  b.edit([&] { b.d.remove(b.right); });
  EXPECT_EQ(count(b), 6u);
  EXPECT_FALSE(b.d.get(b.height));
  EXPECT_EQ(b.d.lostRules(), 4u);  // two corners, vertical, the height
  b.edit([&] { b.d.remove(b.width); });
  EXPECT_EQ(b.d.lostRules(), 0u);  // deleting a dimension itself isn't a surprise
}

TEST(Attachments, RoundingAllCornersKeepsTheSides) {
  Drawing d;
  const EntityId p = d.polyline({{0, 0, 0}, {100, 0, 0}, {100, 60, 0}, {0, 60, 0}}, true);
  const EntityId right = d.rule("vertical", {{p, "s1"}}), last = d.rule("vertical", {{p, "s3"}});
  const EntityId gone = d.rule("fixed", {{p, "v1"}});
  EXPECT_EQ(edit::filletAll(d.d, p, 10), (std::pair<size_t, size_t>{4, 0}));
  ASSERT_EQ(vertices(d, p).size(), 8u);
  EXPECT_FALSE(d.d.get(gone));
  for (EntityId rule : {right, last}) {
    const auto on = anchors(d, rule);
    ASSERT_EQ(on.size(), 1u);
    const size_t i = std::stoul(on[0].part.substr(1));
    EXPECT_NEAR(vertices(d, p)[i].x, vertices(d, p)[(i + 1) % 8].x, 1e-9);
    EXPECT_NEAR(vertices(d, p)[i].x, rule == right ? 100 : 0, 1e-9);
  }
  d.check();
  EXPECT_THROW(edit::filletAll(d.d, p, 10), Error);  // nothing sharp is left
  EXPECT_THROW(edit::filletAll(d.d, right, 10), Error);
}

TEST(Attachments, FilletingAPolylineKeepsWhatStillHolds) {
  Drawing d;
  const EntityId p = d.polyline({{0, 0, 0}, {100, 0, 0}, {100, 60, 0}, {0, 60, 0}}, true);
  const EntityId right = d.rule("vertical", {{p, "s1"}}), far = d.rule("fixed", {{p, "v3"}});
  const EntityId gone = d.rule("fixed", {{p, "v1"}});
  EXPECT_EQ(edit::fillet(d.d, p, {60, 1}, p, {99, 30}, 10), kNoEntity);
  ASSERT_EQ(vertices(d, p).size(), 5u);
  EXPECT_EQ(anchors(d, right), (Anchors{{p, "s2"}}));
  EXPECT_EQ(anchors(d, far), (Anchors{{p, "v4"}}));
  EXPECT_FALSE(d.d.get(gone));
  EXPECT_EQ(d.d.lostRules(), 1u);
  d.check();
  // Its radius changed: the same corner, with the arc between the sides.
  edit::fillet(d.d, p, {60, 1}, p, {99, 40}, 20);
  ASSERT_EQ(vertices(d, p).size(), 5u);
  EXPECT_NEAR(vertices(d, p)[1].x, 80, 1e-9);
  EXPECT_EQ(anchors(d, right), (Anchors{{p, "s2"}}));
  d.check();
  EXPECT_THROW(edit::fillet(d.d, p, {60, 1}, p, {99, 40}, 200), Error);
  EXPECT_THROW(edit::fillet(d.d, p, {60, 1}, p, {40, -1}, 5), Error);  // the same side twice
  EXPECT_EQ(vertices(d, p).size(), 5u);
}

TEST(Attachments, AChamferStaysJoined) {
  Box b;
  const EntityId edge = edit::chamfer(b.d, b.bottom, {60, 0}, b.right, {120, 40}, 10, 20);
  ASSERT_NE(edge, kNoEntity);
  EXPECT_EQ(count(b, "coincident"), 5u);
  EXPECT_FALSE(driving(b, b.width));
  expectAt(b, b.bottom, "end", {110, 0});
  expectAt(b, edge, "end", {120, 20});
  b.check();
  const EntityId top = b.dim("linear", {{b.top, ""}}, 120, {{120, 80, 0}, {0, 80, 0}, {60, 95, 0}});
  b.set(top, "length", 200.0);
  EXPECT_NEAR(geom2d::norm(b.at(edge, "start") - b.at(b.bottom, "end")), 0, 1e-7);
  EXPECT_NEAR(geom2d::norm(b.at(edge, "end") - b.at(b.right, "start")), 0, 1e-7);
  b.check();
  // Without constraints, a chamfer adds none.
  Drawing f;
  edit::chamfer(f.d, f.line({0, 0}, {50, 0}), {10, 0}, f.line({50, 0}, {50, 50}), {50, 40}, 5, 5);
  EXPECT_EQ(count(f), 0u);
}

TEST(Attachments, ACornerCutWithinAPolyline) {
  Drawing d;
  const EntityId p = d.polyline({{0, 0, 0}, {100, 0, 0}, {100, 60, 0}, {0, 60, 0}}, true);
  for (const auto& [kind, part] : {std::pair{"horizontal", "s0"}, {"vertical", "s1"}, {"horizontal", "s2"}, {"vertical", "s3"}}) d.rule(kind, {{p, part}});
  const EntityId w = d.dim("linear", {{p, "s2"}}, 100, {{0, 60, 0}, {100, 60, 0}, {50, 80, 0}});
  edit::chamfer(d.d, p, {50, 0}, p, {100, 30}, 10, 10);
  EXPECT_EQ(count(d), 4u);
  EXPECT_TRUE(driving(d, w));
  EXPECT_EQ(vertices(d, p).size(), 5u);
  d.check();
  edit::chamferAll(d.d, p, 5, 5);
  EXPECT_EQ(count(d), 4u);
  d.check();
}

TEST(Attachments, BreakingALineKeepsWhatHolds) {
  Box b;
  const auto out = edit::breakAt(b.d, b.bottom, {40, 0}, {60, 0});
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(count(b, "coincident"), 4u);  // its corners go with their pieces
  EXPECT_EQ(count(b, "horizontal"), 3u);  // both pieces are level
  EXPECT_FALSE(driving(b, b.width));
  b.check();
}

TEST(Attachments, JoiningKeepsConstraintsOnTheParts) {
  // Four constrained lines become one closed polyline: it is as constrained as they were.
  Box b;
  const auto j = edit::join(b.d, {b.bottom, b.right, b.top, b.left});
  ASSERT_EQ(j.objects.size(), 1u);
  const EntityId p = j.objects[0];
  EXPECT_EQ(b.d.lostRules(), 0u);  // the corners are its vertices now: nothing is lost
  EXPECT_EQ(count(b, "coincident"), 0u);
  EXPECT_EQ(count(b), 5u);
  EXPECT_TRUE(driving(b, b.width));
  EXPECT_EQ(anchors(b, b.width), (Anchors{{p, "s0"}}));
  b.check();
  b.set(b.width, "length", 200.0);
  expectAt(b, p, "v2", {200, 80});
  b.check();
  b.d.undo();
  b.d.undo();
  EXPECT_TRUE(b.d.get(b.left));
  EXPECT_EQ(count(b), 9u);

  // Given the other way round, and against their direction: still on the same places.
  Drawing d;
  const EntityId l = d.line({50, 0}, {0, 0}), m = d.line({50, 0}, {50, 40}), at = d.line({50, 40}, {90, 90});
  const EntityId r = d.rule("coincident", {{m, "end"}, {at, "start"}}), v = d.rule("vertical", {{m, ""}});
  const EntityId q = edit::join(d.d, {l, m}).objects.at(0);
  expectAt(d, q, "v2", {0, 0});  // it runs as the first does
  EXPECT_EQ(anchors(d, r), (Anchors{{q, "v0"}, {at, "start"}}));
  EXPECT_EQ(anchors(d, v), (Anchors{{q, "s0"}}));
  d.check();

  // Lines in line: ends that are ends still hold, a hatch has its boundary once.
  Drawing e;
  const EntityId x = e.line({0, 0}, {50, 0}), y = e.line({50, 0}, {100, 0}), up = e.line({100, 0}, {100, 50});
  e.rule("coincident", {{x, "end"}, {y, "start"}});
  const EntityId c = e.rule("coincident", {{y, "end"}, {up, "start"}});
  EXPECT_EQ(edit::join(e.d, {x, y}).objects, (std::vector<EntityId>{x}));
  EXPECT_EQ(anchors(e, c), (Anchors{{x, "end"}, {up, "start"}}));
  EXPECT_EQ(count(e), 1u);
  e.check();
}

TEST(Attachments, AnArrayHasItsConstraints) {
  Box b;
  const auto copies = edit::array(b.d, all(b), {Affine::translate({200, 0}), Affine::translate({400, 0}), Affine::rotate(geom2d::kPi / 2)});
  EXPECT_EQ(copies.size(), 18u);
  EXPECT_GT(count(b), 27u);
  b.check();
  b.set(copies[4], "length", 60.0);
  expectAt(b, copies[1], "end", {260, 80});
  expectAt(b, copies[7], "end", {520, 80});
  b.check();
}
