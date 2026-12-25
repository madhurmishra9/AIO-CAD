// SPDX-License-Identifier: GPL-3.0-or-later
// The CPU half of the 2D renderer: fonts, styles, entity strokes and wide-line meshes.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

#include "document/document.h"
#include "draw2d/dimension.h"
#include "draw2d/drawing.h"
#include "draw2d/index.h"
#include "draw2d/snap.h"
#include "draw2d/linetypes.h"
#include "error.h"

using namespace aiocad;
using namespace aiocad::draw2d;
using doc::Document;

namespace {

Scene sceneOf(const Document& d) {
  Scene s;
  for (const auto& e : d.snapshot()) s.put(e);
  return s;
}

geom2d::Box2 boxOf(const std::vector<Stroke>& strokes) {
  geom2d::Box2 b;
  for (const auto& s : strokes) {
    for (auto p : s) b.add(p);
  }
  return b;
}

}  // namespace

TEST(Draw2d, Utf8) {
  EXPECT_EQ(utf32("m²"), (std::u32string{U'm', U'²'}));
  EXPECT_EQ(utf32("⌀5"), (std::u32string{U'⌀', U'5'}));
  EXPECT_EQ(utf32("a\xff" "b"), (std::u32string{U'a', 0xFFFD, U'b'}));
  EXPECT_EQ(utf32("\xe2\x8c"), (std::u32string{0xFFFD, 0xFFFD}));  // truncated
}

TEST(Draw2d, StrokeFonts) {
  const StrokeFont& std_ = StrokeFont::named("standard");
  const StrokeFont& simplex = StrokeFont::named("simplex");
  EXPECT_GT(std_.glyphCount(), 200u);
  EXPECT_GT(simplex.glyphCount(), 150u);
  EXPECT_EQ(&StrokeFont::named("nonsense"), &std_);
  for (char32_t c : {U'A', U'z', U'0', U'°', U'±', U'²', U'⌀'}) EXPECT_TRUE(std_.has(c)) << static_cast<int>(c);
  // "A" is 6 wide; letter spacing 3 between glyphs, none after the last.
  EXPECT_DOUBLE_EQ(std_.lineWidth(U"A"), 6);
  EXPECT_DOUBLE_EQ(std_.lineWidth(U"AA"), 15);
  std::vector<Stroke> s;
  std_.layoutLine(U"Å", 0.01, &s);  // a composite: A plus the ring
  const auto b = boxOf(s);
  EXPECT_NEAR(b.max.y, 11.75 + 1.25, 0.02);  // the ring's top
  EXPECT_NEAR(b.min.y, 0, 1e-12);
  // Parsing errors are reported.
  EXPECT_THROW(StrokeFont("[0041] A\n1,2;x,3\n"), Error);
  EXPECT_THROW(StrokeFont("1,2;3,4\n"), Error);
}

TEST(Draw2d, TextLayout) {
  Document d;
  d.begin("t");
  const auto t = d.create("text");
  d.set(t, "text", std::string("AA"));
  d.set(t, "height", 9.0);  // 1 font unit = 1 mm
  d.set(t, "position", doc::Point{100, 50});
  d.commit();
  auto b = boxOf(textMarks(*d.get(t), 0.01).strokes);
  EXPECT_NEAR(b.min.x, 100, 1e-9);
  EXPECT_NEAR(b.max.x, 115, 1e-9);
  EXPECT_NEAR(b.min.y, 50, 1e-9);
  EXPECT_NEAR(b.max.y, 59, 1e-9);
  d.begin("align");
  d.set(t, "halign", std::string("center"));
  d.set(t, "valign", std::string("top"));
  d.set(t, "rotation", 90.0);
  d.commit();
  b = boxOf(textMarks(*d.get(t), 0.01).strokes);
  // Rotated 90°: x' = -y, y' = x. Top-centre at the insertion point.
  EXPECT_NEAR(b.min.x, 100, 1e-9);
  EXPECT_NEAR(b.max.x, 109, 1e-9);
  EXPECT_NEAR(b.min.y, 42.5, 1e-9);
  EXPECT_NEAR(b.max.y, 57.5, 1e-9);
  d.begin("lines");
  d.set(t, "rotation", 0.0);
  d.set(t, "halign", std::string("left"));
  d.set(t, "valign", std::string("baseline"));
  d.set(t, "text", std::string("A\\PA"));
  d.set(t, "multiline", true);
  d.commit();
  b = boxOf(textMarks(*d.get(t), 0.01).strokes);
  EXPECT_NEAR(b.min.y, 50 - 15, 1e-9);  // the second line, 5/3 × 9 below
}

TEST(Draw2d, StylesResolveThroughLayers) {
  Document d;
  d.begin("setup");
  const auto red = d.create("layer", "red");
  d.set(red, "colour", doc::Colour{0xFF0000FF});
  d.set(red, "lineweight", int64_t{50});
  d.set(red, "linetype", std::string("dashed"));
  const auto l = d.create("line");
  d.set(l, "layer", doc::Ref{red});
  const auto l2 = d.create("line");
  d.set(l2, "layer", doc::Ref{red});
  d.set(l2, "colour", doc::Colour{0x00FF00FF});
  d.set(l2, "lineweight", int64_t{13});
  d.set(l2, "linetype", std::string("center"));
  const auto c = d.create("circle");
  d.set(c, "construction", true);
  d.commit();
  const Scene s = sceneOf(d);
  Style st = styleOf(s, *d.get(l));
  EXPECT_EQ(st.rgba, 0xFF0000FFu);
  EXPECT_FLOAT_EQ(st.weight, 0.5f);
  EXPECT_EQ(st.lineType, lineTypeIndex("dashed"));
  st = styleOf(s, *d.get(l2));
  EXPECT_EQ(st.rgba, 0x00FF00FFu);
  EXPECT_FLOAT_EQ(st.weight, 0.13f);
  EXPECT_EQ(st.lineType, lineTypeIndex("center"));
  st = styleOf(s, *d.get(c));
  EXPECT_EQ(st.lineType, constructionLineType());
  EXPECT_EQ(st.rgba & 0xFF, 0x99u);
  EXPECT_FLOAT_EQ(st.weight, kDefaultWeightMm);  // layer 0 says -3: the default
  EXPECT_EQ(lineTypeIndex("no such type"), 0);
}

TEST(Draw2d, EntitiesAndInserts) {
  Document d;
  d.begin("setup");
  const auto c = d.create("circle");  // r 50 at the origin
  const auto pl = d.create("polyline");
  d.set(pl, "vertices", doc::Points{{0, 0, 0}, {10, 0, 1}, {10, 10, 0}});
  const auto pt = d.create("point");
  const auto blue = d.create("layer", "blue");
  d.set(blue, "colour", doc::Colour{0x0000FFFF});
  const auto blk = d.create("block", "mark");
  d.set(blk, "base", doc::Point{5, 0});
  const auto m = d.create("line");  // (0,0)-(100,0) on layer 0, in the block
  d.set(m, "owner", doc::Ref{blk});
  const auto ins = d.create("insert");
  d.set(ins, "block", doc::Ref{blk});
  d.set(ins, "layer", doc::Ref{blue});
  d.set(ins, "position", doc::Point{1000, 0});
  d.set(ins, "rotation", 90.0);
  d.set(ins, "scale_x", 2.0);
  d.set(ins, "scale_y", 2.0);
  const auto outer = d.create("block", "outer");
  const auto nested = d.create("insert");
  d.set(nested, "owner", doc::Ref{outer});
  d.set(nested, "block", doc::Ref{blk});
  const auto ins2 = d.create("insert");
  d.set(ins2, "block", doc::Ref{outer});
  d.set(ins2, "position", doc::Point{0, 500});
  d.commit();
  const Scene s = sceneOf(d);
  EXPECT_EQ(s.members(blk), (std::vector<doc::EntityId>{m}));

  DrawOptions opt;
  opt.tolerance = 0.01;
  const Item ci = draw(s, *d.get(c), opt);
  ASSERT_EQ(ci.parts.size(), 1u);
  ASSERT_EQ(ci.parts[0].strokes.size(), 1u);
  const auto& st = ci.parts[0].strokes[0];
  for (auto p : st) EXPECT_NEAR(geom2d::norm(p), 50, 1e-9);
  // Chordal error within tolerance: the sagitta of each chord.
  for (size_t i = 0; i + 1 < st.size(); ++i) {
    const double half = geom2d::dist(st[i], st[i + 1]) / 2;
    EXPECT_LE(50 - std::sqrt(50 * 50 - half * half), 0.01 + 1e-12);
  }
  EXPECT_NEAR(ci.bounds.max.x, 50, 1e-9);

  const Item pi = draw(s, *d.get(pl), opt);
  ASSERT_EQ(pi.parts[0].strokes.size(), 1u);  // one continuous stroke
  EXPECT_EQ(pi.parts[0].strokes[0].front(), (geom2d::Vec2{0, 0}));
  EXPECT_NEAR(pi.parts[0].strokes[0].back().y, 10, 1e-12);
  EXPECT_NEAR(pi.bounds.max.x, 15, 0.01);  // the half circle bulges out to x = 15 (chords within 0.01)

  EXPECT_EQ(draw(s, *d.get(pt), opt).parts[0].strokes.size(), 2u);

  // The block's line, base (5,0) → origin, scaled 2, rotated 90°, at (1000,0): y from -10 to 190.
  const Item ii = draw(s, *d.get(ins), opt);
  ASSERT_EQ(ii.parts.size(), 1u);
  EXPECT_EQ(ii.parts[0].layer, blue);              // layer 0 members take the insert's layer
  EXPECT_EQ(ii.parts[0].style.rgba, 0x0000FFFFu);  // ...and its colour
  EXPECT_NEAR(ii.bounds.min.y, -10, 1e-9);
  EXPECT_NEAR(ii.bounds.max.y, 190, 1e-9);
  EXPECT_NEAR(ii.bounds.min.x, 1000, 1e-9);
  const Item ni = draw(s, *d.get(ins2), opt);
  EXPECT_NEAR(ni.bounds.min.x, -5, 1e-9);  // nested: outer at (0,500), mark at its origin
  EXPECT_NEAR(ni.bounds.max.y, 500, 1e-9);
  // Blocks themselves draw nothing.
  EXPECT_TRUE(draw(s, *d.get(blk), opt).parts.empty());
}

TEST(Draw2d, PolylineWidthsAreAreas) {
  Document d;
  d.begin("wide");
  const auto l = d.create("polyline");
  d.set(l, "vertices", doc::Points{{0, 0, 0}, {100, 0, 0}, {100, 50, 0}});
  d.set(l, "width", 10.0);
  d.set(l, "lineweight", int64_t{200});
  const auto ring = d.create("polyline");
  d.set(ring, "vertices", doc::Points{{0, 0, 1}, {100, 0, 1}});  // a circle: a donut
  d.set(ring, "closed", true);
  d.set(ring, "width", 20.0);
  const auto dashed = d.create("polyline");
  d.set(dashed, "vertices", doc::Points{{0, 0, 0}, {30, 0, 0}, {30, 30, 0}});
  d.set(dashed, "width", 2.0);
  d.set(dashed, "linetype", std::string("dashed"));  // 12.7 on, 6.35 off
  const auto block = d.create("block", "b");
  const auto inside = d.create("polyline");
  d.set(inside, "owner", doc::Ref{block});
  d.set(inside, "vertices", doc::Points{{0, 0, 0}, {10, 0, 0}});
  d.set(inside, "width", 1.0);
  const auto insert = d.create("insert");
  d.set(insert, "block", doc::Ref{block});
  d.set(insert, "scale_x", 3.0);
  d.set(insert, "scale_y", 3.0);
  d.commit();
  const Scene s = sceneOf(d);
  auto drawn = [&](doc::EntityId id, double ltscale = 1) {
    DrawOptions o;
    o.ltscale = ltscale;
    return draw(s, *d.get(id), o);
  };
  auto areaOf = [](const Item& it) {
    double a = 0;
    for (const auto& p : it.parts.at(0).fills) a += area(p);
    return a;
  };

  // Square ends, a sharp corner; the line weight doesn't add to it.
  Item it = drawn(l);
  ASSERT_EQ(it.parts.size(), 1u);
  EXPECT_TRUE(it.parts[0].wide);
  EXPECT_EQ(it.parts[0].style.weight, 0);
  EXPECT_NEAR(areaOf(it), 100 * 10 + 50 * 10 + 5 * 5 - 5 * 5, 0.01);
  EXPECT_NEAR(it.bounds.min.x, 0, 1e-3);
  EXPECT_NEAR(it.bounds.min.y, -5, 1e-3);
  EXPECT_NEAR(it.bounds.max.x, 105, 1e-3);
  EXPECT_EQ(it.parts[0].strokes.size(), 1u);  // the thin line that shows it from afar
  EXPECT_EQ(distanceTo(it, {50, 4}, false, {}), 0);

  it = drawn(ring);
  ASSERT_EQ(it.parts[0].fills.size(), 1u);
  EXPECT_EQ(it.parts[0].fills[0].size(), 2u);  // with its hole
  EXPECT_NEAR(areaOf(it), geom2d::kPi * (60 * 60 - 40 * 40), 10);

  // 60 long: dashes at 0, 19.05 (round the corner) and 38.1, and what is left at 57.15.
  it = drawn(dashed);
  EXPECT_EQ(it.parts[0].fills.size(), 4u);
  EXPECT_NEAR(areaOf(it), 2 * (3 * 12.7 + 2.85), 0.01);
  EXPECT_NEAR(areaOf(drawn(dashed, 10)), 2 * 60, 0.01);  // one dash is longer than the line
  EXPECT_NEAR(areaOf(drawn(dashed, 1e-4)), 2 * 60, 0.01);  // too many to draw: without the gaps

  // In a block it scales.
  EXPECT_NEAR(areaOf(drawn(insert)), 30 * 3, 0.01);
  // Construction geometry has no width.
  d.begin("construction");
  d.set(l, "construction", true);
  d.commit();
  EXPECT_TRUE(draw(sceneOf(d), *d.get(l), {}).parts.at(0).fills.empty());
}

TEST(Draw2d, LineMeshesAndBatches) {
  LineMesh mesh;
  mesh.origin = {100, 100};
  mesh.append({{100, 100}, {110, 100}, {110, 120}});
  ASSERT_EQ(mesh.segments(), 2u);
  ASSERT_EQ(mesh.vertices.size(), 8u);
  EXPECT_EQ(mesh.vertices[0].x, 0);
  EXPECT_EQ(mesh.vertices[0].ox, 10);
  EXPECT_EQ(mesh.vertices[2].along, 10);
  EXPECT_EQ(mesh.vertices[6].along, 30);  // the second segment's end
  EXPECT_EQ(mesh.vertices[0].side, 1);
  EXPECT_EQ(mesh.vertices[2].side, -1);
  EXPECT_EQ(mesh.bounds.max.y, 120);
  mesh.append({{0, 0}});  // a dot still makes a quad
  EXPECT_EQ(mesh.segments(), 3u);
  EXPECT_NE(mesh.vertices.back().x, mesh.vertices.back().ox);

  Item a, b;
  a.parts.push_back({1, Style{0xFF0000FF}, {{{0, 0}, {1, 0}}}});
  b.parts.push_back({1, Style{0xFF0000FF}, {{{0, 1}, {1, 1}}}});
  b.parts.push_back({2, Style{0xFF0000FF}, {{{0, 2}, {1, 2}}}});
  const auto batches = batch({&a, &b}, {0, 0});
  ASSERT_EQ(batches.size(), 2u);
  EXPECT_EQ(batches.begin()->second.segments(), 2u);
}

TEST(Draw2d, IndexAndHitTests) {
  // 10 000 small boxes on a grid, queried against brute force.
  std::vector<std::pair<doc::EntityId, geom2d::Box2>> boxes;
  for (int i = 0; i < 10000; ++i) {
    const double x = (i % 100) * 10.0, y = (i / 100) * 10.0;
    boxes.push_back({doc::EntityId(i + 1), geom2d::Box2{{x, y}, {x + 4 + (i % 7), y + 3}}});
  }
  Index index;
  index.build(boxes);
  EXPECT_EQ(index.size(), boxes.size());
  for (const geom2d::Box2 q : {geom2d::Box2{{-5, -5}, {1, 1}}, geom2d::Box2{{333, 555}, {401, 602}},
                               geom2d::Box2{{-1e9, -1e9}, {1e9, 1e9}}, geom2d::Box2{{2000, 0}, {3000, 1}}}) {
    std::vector<doc::EntityId> got, want;
    index.query(q, [&](doc::EntityId id, const geom2d::Box2&) { got.push_back(id); });
    for (const auto& [id, b] : boxes) {
      if (b.overlaps(q)) want.push_back(id);
    }
    std::sort(got.begin(), got.end());
    EXPECT_EQ(got, want);
  }
  Index empty;
  empty.build({});
  int n = 0;
  empty.query(geom2d::Box2{{0, 0}, {1, 1}}, [&](doc::EntityId, const geom2d::Box2&) { ++n; });
  EXPECT_EQ(n, 0);

  // Hit tests against strokes.
  Item it;
  it.parts.push_back({7, Style{}, {{{0, 0}, {10, 0}, {10, 10}}}});
  it.bounds = geom2d::Box2{{0, 0}, {10, 10}};
  EXPECT_NEAR(distanceTo(it, {5, 1}, false, nullptr), 1, 1e-12);
  EXPECT_NEAR(distanceTo(it, {12, 5}, false, nullptr), 2, 1e-12);
  EXPECT_NEAR(distanceTo(it, {5, 5}, false, nullptr), 5, 1e-12);
  EXPECT_EQ(distanceTo(it, {5, 5}, true, nullptr), 0);  // text: inside the bounds counts
  const PartFilter hidden = [](const Part& p) { return p.layer != 7; };
  EXPECT_EQ(distanceTo(it, {5, 1}, false, hidden), HUGE_VAL);
  EXPECT_TRUE(inside(it, geom2d::Box2{{-1, -1}, {11, 11}}, nullptr));
  EXPECT_FALSE(inside(it, geom2d::Box2{{-1, -1}, {11, 9}}, nullptr));
  EXPECT_TRUE(crosses(it, geom2d::Box2{{4, -1}, {6, 1}}, nullptr));    // across the first segment
  EXPECT_FALSE(crosses(it, geom2d::Box2{{2, 2}, {8, 8}}, nullptr));    // inside the L, touching nothing
  EXPECT_FALSE(crosses(it, geom2d::Box2{{4, -1}, {6, 1}}, hidden));
  EXPECT_TRUE(segmentTouches({0, 0}, {10, 10}, geom2d::Box2{{4, 4}, {5, 5}}));
  EXPECT_FALSE(segmentTouches({0, 0}, {10, 10}, geom2d::Box2{{6, 0}, {9, 3}}));
  EXPECT_TRUE(segmentTouches({0, 1}, {10, 1}, geom2d::Box2{{2, 1}, {3, 2}}));  // along an edge
}

namespace {
// Snaps against every drawable entity of a document (no index: the tests are small).
SnapResult snapIn(const Document& d, const SnapQuery& q, std::vector<SnapGeometry>* keep) {
  const Scene s = sceneOf(d);
  keep->clear();
  std::vector<doc::EntityId> ids;
  for (const auto& e : d.snapshot()) {
    if (e.type == "layer" || e.type == "document" || e.type == "block") continue;
    auto owner = e.props.find("owner");
    if (owner != e.props.end() && std::get<doc::Ref>(owner->second).id != doc::kNoEntity) continue;
    keep->push_back(snapGeometry(s, e));
    ids.push_back(e.id);
  }
  std::vector<SnapCandidate> near;
  for (size_t i = 0; i < ids.size(); ++i) near.push_back({ids[i], &(*keep)[i]});
  return snap(near, q);
}
}  // namespace

TEST(Draw2d, Snaps) {
  Document d;
  d.begin("setup");
  const auto l = d.create("line");  // (0,0)-(100,0)
  const auto l2 = d.create("line");
  d.set(l2, "start", doc::Point{50, -50});
  d.set(l2, "end", doc::Point{50, 50});
  const auto c = d.create("circle");
  d.set(c, "centre", doc::Point{200, 0});
  d.set(c, "radius", 20.0);
  const auto pl = d.create("polyline");
  d.set(pl, "vertices", doc::Points{{0, 100, 0}, {40, 100, 0}, {40, 140, 0}});
  const auto pt = d.create("point");
  d.set(pt, "position", doc::Point{300, 300});
  const auto blk = d.create("block", "b");
  const auto m = d.create("line");
  d.set(m, "owner", doc::Ref{blk});
  d.set(m, "end", doc::Point{10, 0});
  const auto ins = d.create("insert");
  d.set(ins, "block", doc::Ref{blk});
  d.set(ins, "position", doc::Point{500, 0});
  d.set(ins, "rotation", 90.0);
  d.commit();
  std::vector<SnapGeometry> keep;
  auto at = [&](double x, double y, uint32_t kinds = kSnapAll & ~kSnapGrid) {
    SnapQuery q;
    q.cursor = {x, y};
    q.aperture = 3;
    q.kinds = kinds;
    return snapIn(d, q, &keep);
  };
  SnapResult r = at(1, 1);
  EXPECT_EQ(r.kind, kSnapEndpoint);
  EXPECT_EQ(r.point, (geom2d::Vec2{0, 0}));
  EXPECT_EQ(r.id, l);
  r = at(26, 1);
  EXPECT_EQ(r.kind, kSnapNearest);  // nothing specific within 3 mm
  EXPECT_NEAR(r.point.x, 26, 1e-12);
  EXPECT_NEAR(r.point.y, 0, 1e-12);
  r = at(51, 1);
  EXPECT_EQ(r.kind, kSnapIntersection);  // both midpoints are the crossing too: the crossing wins
  r = at(51, 1, kSnapMidpoint);
  EXPECT_EQ(r.kind, kSnapMidpoint);
  EXPECT_EQ(r.point, (geom2d::Vec2{50, 0}));
  r = at(51, 1, kSnapIntersection);
  EXPECT_EQ(r.kind, kSnapIntersection);
  EXPECT_EQ(r.id, l);
  EXPECT_EQ(r.id2, l2);
  r = at(219, 1);
  EXPECT_EQ(r.kind, kSnapQuadrant);
  EXPECT_EQ(r.point, (geom2d::Vec2{220, 0}));
  r = at(200 + 20 * std::cos(1.0), 20 * std::sin(1.0) + 0.5);
  EXPECT_EQ(r.kind, kSnapCentre);  // on the circle, nothing closer: its centre
  EXPECT_EQ(r.point, (geom2d::Vec2{200, 0}));
  r = at(39, 101);
  EXPECT_EQ(r.kind, kSnapEndpoint);  // a polyline vertex
  EXPECT_EQ(r.point, (geom2d::Vec2{40, 100}));
  r = at(301, 299);
  EXPECT_EQ(r.kind, kSnapNode);
  r = at(500.5, 9);
  EXPECT_EQ(r.kind, kSnapEndpoint);  // the block's line, rotated: (500, 10)
  EXPECT_NEAR(r.point.x, 500, 1e-9);
  EXPECT_NEAR(r.point.y, 10, 1e-9);
  EXPECT_EQ(r.id, ins);
  r = at(500.5, 0.5);
  EXPECT_EQ(r.kind, kSnapInsertion);  // the member's start is there too: the insertion point wins
  // Perpendicular and tangent need the previous point.
  SnapQuery q;
  q.cursor = {70, 1};
  q.aperture = 3;
  q.kinds = kSnapPerpendicular;
  q.from = geom2d::Vec2{70, 30};
  r = snapIn(d, q, &keep);
  EXPECT_EQ(r.kind, kSnapPerpendicular);
  EXPECT_EQ(r.point, (geom2d::Vec2{70, 0}));
  q.kinds = kSnapTangent;
  q.from = geom2d::Vec2{200, 40};  // tangents from (200, 40) touch at y = 10
  q.cursor = {200 + 20 * std::cos(geom2d::kPi / 6) + 1, 10};
  r = snapIn(d, q, &keep);
  EXPECT_EQ(r.kind, kSnapTangent);
  EXPECT_NEAR(r.point.y, 10, 1e-9);
  // Grid: when nothing else is near.
  r = at(1003, 996, kSnapAll);
  EXPECT_EQ(r.kind, kSnapGrid);
  EXPECT_EQ(r.point, (geom2d::Vec2{1000, 1000}));
  r = at(1003, 996);
  EXPECT_EQ(r.kind, kSnapNone);
  EXPECT_EQ(r.point, (geom2d::Vec2{1003, 996}));
}

TEST(Draw2d, DimensionValuesAndText) {
  EXPECT_EQ(formatLength(1250.5, "mm", 2), "1250.5");
  EXPECT_EQ(formatLength(1250, "mm", 2), "1250");
  EXPECT_EQ(formatLength(1234.567, "mm", 2), "1234.57");
  EXPECT_EQ(formatLength(1250, "cm", 1), "125");
  EXPECT_EQ(formatLength(2500, "m", 3), "2.5");
  EXPECT_EQ(formatLength(88.9, "in", 2), "3.5\"");
  EXPECT_EQ(formatLength(6096, "ft-in", 2), "20'-0\"");
  EXPECT_EQ(formatLength(3822.7, "ft-in", 2), "12'-6.5\"");
  EXPECT_EQ(formatLength(304.79, "ft-in", 0), "1'-0\"");  // 11.9996" rounds up to a foot
  EXPECT_EQ(formatAngle(45, 2), "45\u00B0");

  Document d;
  d.begin("dims");
  auto dim = [&](const char* kind, doc::Points p, double rot = 0, const char* text = "") {
    const auto id = d.create("dimension");
    d.set(id, "kind", std::string(kind));
    d.set(id, "points", p);
    d.set(id, "rotation", rot);
    d.set(id, "text", std::string(text));
    return id;
  };
  const auto lin = dim("linear", {{0, 0, 0}, {30, 40, 0}, {0, 60, 0}});
  const auto ver = dim("linear", {{0, 0, 0}, {30, 40, 0}, {-10, 0, 0}}, 90);
  const auto ali = dim("aligned", {{0, 0, 0}, {30, 40, 0}, {-8, 6, 0}});
  const auto ang = dim("angular", {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {7, 7, 0}});
  const auto reflex = dim("angular", {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {-7, -7, 0}});
  const auto rad = dim("radial", {{0, 0, 0}, {25, 0, 0}, {10, 10, 0}});
  const auto dia = dim("diameter", {{-25, 0, 0}, {25, 0, 0}, {0, 0, 0}}, 0, "<> TYP");
  const auto over = dim("aligned", {{0, 0, 0}, {30, 40, 0}, {-8, 6, 0}}, 0, "WALL");
  d.commit();
  const auto e = [&](doc::EntityId id) { return *d.get(id); };
  EXPECT_DOUBLE_EQ(dimensionValue(e(lin)), 30);
  EXPECT_DOUBLE_EQ(dimensionValue(e(ver)), 40);
  EXPECT_DOUBLE_EQ(dimensionValue(e(ali)), 50);
  EXPECT_NEAR(dimensionValue(e(ang)), 90, 1e-12);
  EXPECT_NEAR(dimensionValue(e(reflex)), 270, 1e-12);
  EXPECT_DOUBLE_EQ(dimensionValue(e(rad)), 25);
  EXPECT_DOUBLE_EQ(dimensionValue(e(dia)), 50);

  const auto docEntity = d.get(doc::kDocumentEntity);
  DimStyle st = DimStyle::of(docEntity ? &*docEntity : nullptr);
  EXPECT_EQ(st.textHeight, 2.5);
  EXPECT_EQ(dimensionText(e(lin), st), "30");
  EXPECT_EQ(dimensionText(e(ang), st), "90\u00B0");
  EXPECT_EQ(dimensionText(e(rad), st), "R25");
  EXPECT_EQ(dimensionText(e(dia), st), "\u00D850 TYP");
  EXPECT_EQ(dimensionText(e(over), st), "WALL");
  st.units = "ft-in";
  EXPECT_EQ(dimensionText(e(ali), st), "0'-1.97\"");

  // Geometry: the linear dimension line sits at y = 60 from x = 0 to 30; extension lines start
  // the offset away from the measured points and run the overshoot past the line.
  const auto ls = dimensionMarks(e(lin), DimStyle{}, 0.01).strokes;
  ASSERT_FALSE(ls.empty());
  const auto has = [&](geom2d::Vec2 a, geom2d::Vec2 b) {
    return std::any_of(ls.begin(), ls.end(), [&](const Stroke& s) {
      return s.size() == 2 && geom2d::dist(s[0], a) < 1e-9 && geom2d::dist(s[1], b) < 1e-9;
    });
  };
  EXPECT_TRUE(has({0, 0.625}, {0, 61.25}));
  EXPECT_TRUE(has({30, 40.625}, {30, 61.25}));
  EXPECT_TRUE(has({0, 60}, {30, 60}));
  const auto box = boxOf(ls);
  EXPECT_NEAR(box.min.x, 0, 1e-9);  // the arrows point out from inside the extension lines
  EXPECT_NEAR(box.max.x, 30, 1e-9);
  EXPECT_GT(box.max.y, 62);  // text above the line: 60 + gap + cap height
  EXPECT_LT(box.max.y, 60 + 0.625 + 2.5 / 3 + 2.5 + 0.01);  // gap, descender, cap height

  // A short dimension puts its arrows outside.
  const auto shortDim = [&] {
    doc::Entity x = e(lin);
    x.props["points"] = doc::Points{{0, 0, 0}, {4, 0, 0}, {0, 10, 0}};
    return dimensionMarks(x, DimStyle{}, 0.01).strokes;
  }();
  EXPECT_LT(boxOf(shortDim).min.x, -4);

  // Angular: the arc's radius is |p3|; the reflex one goes round the other way.
  const auto as = dimensionMarks(e(ang), DimStyle{}, 0.001).strokes;
  const auto rb = boxOf(dimensionMarks(e(reflex), DimStyle{}, 0.001).strokes);
  EXPECT_NEAR(boxOf(as).min.x, 0, 0.5);  // only the first quadrant (and the arrows)
  EXPECT_LT(rb.min.x, -9.8);
  EXPECT_LT(rb.min.y, -9.8);

  // Radial with the text outside: the leader runs from the circle out to it.
  const auto rs = dimensionMarks(e(rad), DimStyle{}, 0.01).strokes;
  EXPECT_TRUE(std::any_of(rs.begin(), rs.end(), [](const Stroke& s) {
    return s.size() == 2 && geom2d::dist(s[0], {0, 0}) < 1e-9 &&
           geom2d::dist(s[1], geom2d::Vec2{25, 25} / std::sqrt(2.0)) < 1e-9;
  }));

  // Drawn through the scene with the document's style; picking finds it.
  const Scene sc = sceneOf(d);
  const Item it = draw(sc, e(lin), DrawOptions{});
  EXPECT_FALSE(it.parts.empty());
  EXPECT_TRUE(it.bounds.contains({15, 60}));
}
