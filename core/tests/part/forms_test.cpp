// SPDX-License-Identifier: GPL-3.0-or-later
// Holes, copies, sweeps, lofts and slanted faces against volumes worked out by hand.
#include <gtest/gtest.h>

#include <algorithm>
#include <set>

#include "document/shapes.h"
#include "part_test_util.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {
constexpr double kPi = geom2d::kPi;
double vol(const Solid& s) { return volumeOf(s.shape()); }
std::vector<std::string> names(const Solid& s) {
  std::vector<std::string> out;
  for (int i = 1; i <= s.faces().Extent(); ++i) out.push_back(s.name(s.faces()(i)));
  std::sort(out.begin(), out.end());
  return out;
}
std::string nameAt(const Solid& s, const gp_Pnt& p) { return s.name(through(s, TopAbs_FACE, {p}).at(0)); }
size_t distinct(const Solid& s) {
  const auto n = names(s);
  return std::set<std::string>(n.begin(), n.end()).size();
}
Profile on(const Frame& f, std::vector<SketchCurve> curves) { return outlineOf(std::move(curves))(f); }
SketchCurve arc(const std::string& name, double x, double y, double r, double from, double to) {
  return {name, geom2d::Arc{{x, y}, r, from * kPi / 180, to * kPi / 180}};
}
// Upright, facing along -X: its x is world y, its y is world z.
const Frame kUpright{gp_Ax3(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0), gp_Dir(0, 1, 0))};
const Solid& thePlate() {  // on first use: where OCCT is linked statically, its globals may come after ours
  static const Solid s = raise(rect(0, 0, 100, 60), 0, 10, 1);
  return s;
}
}  // namespace

TEST(Holes, PlainBoredAndSunk) {
  const std::vector<HoleAt> at{{"5", {20, 20}}, {"6", {80, 20}}};
  HoleForm h;
  h.diameter = 6;
  const auto drill = [&] { return combineAll(thePlate(), holes(at, level(10), h, &thePlate(), 9), Result::Cut, 9); };
  const double plate = 60000, pipe = 9 * kPi;
  EXPECT_NEAR(vol(drill()), plate - 2 * pipe * 10, 1e-6);
  EXPECT_EQ(names(drill()), (std::vector<std::string>{"1/1", "1/2", "1/3", "1/4", "1/end", "1/start", "9/5", "9/6"}));
  h.head = HoleForm::Counterbore, h.headDiameter = 10, h.headDepth = 4;
  EXPECT_NEAR(vol(drill()), plate - 2 * (25 * kPi * 4 + pipe * 6), 1e-6);
  EXPECT_EQ(nameAt(drill(), {24, 20, 6}), "9/5:seat");
  h.head = HoleForm::Countersink;  // 90°: 2 deep
  EXPECT_NEAR(vol(drill()), plate - 2 * (kPi * 2 / 3 * (25 + 15 + 9) + pipe * 8), 1e-6);
  h.head = HoleForm::Plain, h.through = false, h.depth = 5, h.tip = 90;
  EXPECT_NEAR(vol(drill()), plate - 2 * (pipe * 5 + pipe * 3 / 3), 1e-6);
  EXPECT_EQ(nameAt(drill(), {20, 20, 2}), "9/5:tip");
  h.tip = 180;
  EXPECT_NEAR(vol(drill()), plate - 2 * pipe * 5, 1e-6);
  EXPECT_EQ(drill().unnamed(), 0u);
  h.through = true, h.reverse = true;
  EXPECT_EQ(failure(drill), "the body is on the other side of the sketch");
  EXPECT_EQ(failure([&] { holes({}, level(10), h, &thePlate(), 9); }), "the sketch has no points or circles to drill at");
}

TEST(Copies, MovedTurnedAndMirrored) {
  const Solid peg = raise({circle("5", 10, 10, 3)}, 10, 5, 2);
  std::vector<Copy> row;
  for (int i = 1; i < 5; ++i) {
    gp_Trsf t;
    t.SetTranslation(gp_Vec(20 * i, 0, 0));
    row.push_back({t, "*" + std::to_string(i + 1)});
  }
  const Solid all = combineAll(combine(thePlate(), peg, Result::Add, 2), copies(peg, row, 20), Result::Add, 20);
  EXPECT_NEAR(vol(all), 60000 + 5 * 9 * kPi * 5, 1e-6);
  EXPECT_EQ(all.unnamed(), 0u);
  EXPECT_EQ(all.name(through(all, TopAbs_FACE, {{53, 10, 12}}).at(0)), "20<2/5*3>");
  EXPECT_EQ(doc::stepsNamedIn("20<2/5*3>"), (std::vector<EntityId>{2, 20}));
  // Copies that overlap each other, and some that miss.
  std::vector<Copy> dense;
  for (int i = 1; i < 12; ++i) {
    gp_Trsf t;
    t.SetTranslation(gp_Vec(4 * i, 0, i == 11 ? 500 : -5));
    dense.push_back({t, "*" + std::to_string(i)});
  }
  const Solid slot = combineAll(thePlate(), copies(peg, dense, 20), Result::Cut, 20);
  const double lens = 2 * 9 * std::acos(2.0 / 3) - 4 * std::sqrt(5.0);  // where two of them overlap
  EXPECT_NEAR(vol(slot), 60000 - 5 * (10 * 9 * kPi - 9 * lens), 1e-5);
  gp_Trsf mirror;
  mirror.SetMirror(gp_Ax2(gp_Pnt(50, 0, 0), gp_Dir(1, 0, 0)));
  const Solid wedge = raise({line("1", 5, 5, 25, 5), line("2", 25, 5, 5, 15), line("3", 5, 15, 5, 5)}, 10, 5, 3);
  const Solid twin = combineAll(thePlate(), copies(wedge, {{mirror, ""}}, 21), Result::Add, 21);
  EXPECT_NEAR(vol(twin), 60000 + 500, 1e-6);
  EXPECT_EQ(twin.name(through(twin, TopAbs_FACE, {{95, 10, 12}}).at(0)), "21<3/3>");
  gp_Trsf away;
  away.SetTranslation(gp_Vec(0, 0, 900));
  EXPECT_NE(failure([&] { combineAll(thePlate(), copies(peg, {{away, ""}}, 20), Result::Cut, 20); }), "");
}

TEST(Sweep, AlongLinesAndArcs) {
  const auto square = rect(-1, -1, 1, 1);
  // 30 along X, a quarter turn of radius 10, 20 along Y. (Names by path curve: 7, 8, 9.)
  const std::vector<SketchCurve> path{line("9", 40, 10, 40, 30), arc("8", 30, 10, 10, 270, 360), line("7", 0, 0, 30, 0)};
  const Solid s = sweep(on(kUpright, square), path, level(0), 5);
  EXPECT_NEAR(vol(s), 4 * (30 + 5 * kPi + 20), 1e-4);
  EXPECT_EQ(s.unnamed(), 0u);
  EXPECT_EQ(s.faces().Extent(), 10);  // what lies in one plane is one face
  EXPECT_EQ(distinct(s), 10u);
  EXPECT_EQ(s.name(through(s, TopAbs_FACE, {{15, 0, 1}}).at(0)), "5/3@7");
  EXPECT_EQ(s.name(through(s, TopAbs_FACE, {{41, 20, 0}}).at(0)), "5/4@9");
  EXPECT_EQ(s.name(through(s, TopAbs_FACE, {{0, 0.5, 0.5}}).at(0)), "5/start");
  // A pipe with a hole through it, round a sharp corner.
  const Solid pipe = sweep(on(kUpright, {circle("1", 0, 0, 3), circle("2", 0, 0, 2)}),
                           {line("7", 0, 0, 30, 0), line("8", 30, 0, 30, 40)}, level(0), 5);
  EXPECT_NEAR(vol(pipe), 5 * kPi * 70, 1e-3);
  EXPECT_EQ(pipe.unnamed(), 0u);
  // Round and round: a closed path, the outline beside its middle.
  const Solid ring = sweep(on({gp_Ax3(gp_Pnt(20, 0, 0), gp_Dir(0, 1, 0), gp_Dir(1, 0, 0))}, {circle("1", 0, 0, 2)}),
                           {circle("7", 0, 0, 20)}, level(0), 5);
  EXPECT_NEAR(vol(ring), 4 * kPi * 2 * kPi * 20, 1e-2);
}

TEST(Sweep, SaysWhyItCannot) {
  const auto go = [&](std::vector<SketchCurve> path, double size = 1) {
    return failure([&] { sweep(on(kUpright, rect(-size, -size, size, size)), path, level(0), 5); });
  };
  EXPECT_EQ(go({}), "there is nothing in the sketch of its path");
  EXPECT_EQ(go({line("1", 0, 0, 10, 0), line("2", 20, 0, 30, 0)}), "its path is in several pieces");
  EXPECT_EQ(go({line("1", 0, 0, 10, 0), line("2", 10, 0, 30, 0), line("3", 10, 0, 10, 30)}),
            "its path branches: it must run on from curve to curve");
  EXPECT_NE(go({line("7", 0, 0, 30, 0), arc("8", 30, 2, 2, 270, 360), line("9", 32, 2, 32, 30)}, 5), "");
  EXPECT_EQ(go({line("7", 0, 0, 30, 0), line("8", 30, 0, 30, 20), line("9", 30, 20, 15, 20), line("10", 15, 20, 15, -20)}),
            "it would run into itself: the path turns too sharply for the outline, or crosses itself");
}

TEST(Loft, StraightAndSmooth) {
  // A frustum.
  const auto at = [](double z, double half) { return on(level(z), rect(-half, -half, half, half)); };
  const Solid cut = loft({at(0, 10), at(30, 5)}, true, 6);
  EXPECT_NEAR(vol(cut), 30.0 / 3 * (400 + 200 + 100), 1e-5);
  EXPECT_EQ(cut.unnamed(), 0u);
  EXPECT_EQ(names(cut), (std::vector<std::string>{"6/1", "6/2", "6/3", "6/4", "6/end", "6/start"}));
  const Solid two = loft({at(0, 10), at(30, 5), at(60, 10)}, true, 6);
  EXPECT_NEAR(vol(two), 14000, 1e-4);
  const Solid smooth = loft({at(0, 10), at(30, 5), at(60, 10)}, false, 6);
  EXPECT_GT(vol(smooth), 6000);
  EXPECT_LT(vol(smooth), 14000);
  EXPECT_EQ(smooth.unnamed(), 0u);
  // From a square to a circle.
  const Solid round = loft({at(0, 10), on(level(20), {circle("9", 0, 0, 8)})}, false, 6);
  EXPECT_GT(vol(round), 20 * 64 * kPi);
  EXPECT_LT(vol(round), 8000);
  EXPECT_EQ(round.unnamed(), 0u);
  auto holed = rect(-10, -10, 10, 10);
  holed.push_back(circle("5", 0, 0, 2));
  EXPECT_EQ(failure([&] { loft({at(0, 10), on(level(20), holed)}, false, 6); }), "outline 2 must be one closed outline without holes");
}

TEST(Draft, SlantsFaces) {
  const Solid box = raise(rect(0, 0, 40, 40), 0, 20, 1);
  const auto sides = through(box, TopAbs_FACE, {{0, 20, 10}, {40, 20, 10}, {20, 0, 10}, {20, 40, 10}});
  const gp_Ax3 ground(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1));
  const double t = 20 * std::tan(5 * kPi / 180), top = 40 - 2 * t;
  const double taper = 20.0 / 3 * (1600 + 40 * top + top * top);
  const Solid slim = draft(box, sides, ground, 5, false, 8);
  EXPECT_NEAR(vol(slim), taper, 1e-5);
  EXPECT_EQ(names(slim), names(box));
  const double foot = 40 + 2 * t;
  EXPECT_NEAR(vol(draft(box, sides, ground, 5, true, 8)), 20.0 / 3 * (1600 + 40 * foot + foot * foot), 1e-5);
  EXPECT_NEAR(vol(box), 32000, 1e-6);
  EXPECT_NE(failure([&] { draft(box, sides, ground, 60, false, 8); }), "");
  EXPECT_EQ(failure([&] { draft(box, through(box, TopAbs_FACE, {{20, 20, 20}}), ground, 5, false, 8); }),
            "the face can't be slanted by 5°");
  // A boss, and a face that ends in a rounding.
  const Solid boss = combine(box, raise({circle("5", 20, 20, 8)}, 20, 10, 2), Result::Add, 2);
  const double r = 8 - 10 * std::tan(3 * kPi / 180);
  EXPECT_NEAR(vol(draft(boss, through(boss, TopAbs_FACE, {{28, 20, 25}}), {gp_Pnt(0, 0, 20), gp_Dir(0, 0, 1)}, 3, false, 8)),
              32000 + kPi * 10 / 3 * (64 + 8 * r + r * r), 1e-4);
}
