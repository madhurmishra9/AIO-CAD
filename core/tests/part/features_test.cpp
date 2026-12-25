// SPDX-License-Identifier: GPL-3.0-or-later
// Features against volumes worked out by hand, and what they say when they can't be made.
#include <gtest/gtest.h>

#include <algorithm>

#include "part_test_util.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {
constexpr double kPi = geom2d::kPi;
const ProfileOn& square() {  // on first use: where OCCT is linked statically, its globals may come after ours
  static const ProfileOn s = outlineOf(rect(0, 0, 20, 10));
  return s;
}
double vol(const Solid& s) { return volumeOf(s.shape()); }
std::vector<std::string> names(const Solid& s) {
  std::vector<std::string> out;
  for (int i = 1; i <= s.faces().Extent(); ++i) out.push_back(s.name(s.faces()(i)));
  std::sort(out.begin(), out.end());
  return out;
}
Solid boxAt(double x0, double y0, double z0, double x1, double y1, double z1, EntityId step) {
  return raise(rect(x0, y0, x1, y1), z0, z1 - z0, step);
}
}  // namespace

TEST(Extrude, LengthsAndDirections) {
  const Solid up = extrude(square(), level(5), {Extent::Length, 30}, nullptr, 7);
  EXPECT_NEAR(vol(up), 6000, 1e-6);
  EXPECT_EQ(names(up), (std::vector<std::string>{"7/1", "7/2", "7/3", "7/4", "7/end", "7/start"}));
  EXPECT_EQ(up.name(through(up, TopAbs_FACE, {{5, 5, 35}}).at(0)), "7/end");
  EXPECT_EQ(up.name(through(up, TopAbs_EDGE, {{0, 0, 10}}).at(0)), "7/1&7/4");
  const Solid down = extrude(square(), level(5), {Extent::Length, 30, true}, nullptr, 7);
  EXPECT_NEAR(vol(down), 6000, 1e-6);  // not inside out
  EXPECT_EQ(down.name(through(down, TopAbs_FACE, {{5, 5, -25}}).at(0)), "7/end");
  const Solid both = extrude(square(), level(5), {Extent::Symmetric, 30}, nullptr, 7);
  EXPECT_NEAR(vol(both), 6000, 1e-6);
  EXPECT_EQ(through(both, TopAbs_FACE, {{5, 5, 20}, {5, 5, -10}}).size(), 2u);
}

TEST(Extrude, SeveralOutlinesWithHoles) {
  auto c = rect(0, 0, 100, 50);
  c.push_back(circle("5", 25, 25, 10));
  c.push_back(circle("6", 75, 25, 10));
  c.push_back(circle("7", 200, 0, 5));
  const Solid s = raise(c, 0, 10, 3);
  EXPECT_NEAR(vol(s), (5000 - 200 * kPi + 25 * kPi) * 10, 1e-5);
  EXPECT_EQ(subShapes(s.shape(), TopAbs_SOLID).Extent(), 2);
  EXPECT_EQ(s.unnamed(), 0u);
}

TEST(Extrude, ThroughAndUpToAFace) {
  const Solid body = boxAt(-10, -10, 0, 50, 50, 40, 1);
  const Solid cut = combine(body, extrude(square(), level(40), {Extent::Through, 0, true}, &body, 2), Result::Cut, 2);
  EXPECT_NEAR(vol(cut), 60 * 60 * 40 - 200 * 40, 1e-5);
  EXPECT_EQ(cut.unnamed(), 0u);
  EXPECT_EQ(failure([&] { extrude(square(), level(40), {Extent::Through}, &body, 2); }), "the body is on the other side of the sketch");
  EXPECT_EQ(failure([&] { extrude(square(), level(40), {Extent::Through}, nullptr, 2); }), "there is no body to go through");

  // Up to a parallel face, a slanted one and a round one.
  const auto to = [&](const Solid& s, gp_Pnt p, double z = 0, bool reverse = false) {
    Extent e{Extent::ToFace, 0, reverse};
    e.target = TopoDS::Face(through(s, TopAbs_FACE, {p}).at(0));
    return extrude(square(), level(z), e, nullptr, 2);
  };
  EXPECT_NEAR(vol(to(body, {5, 5, 40})), 8000, 1e-6);
  const Solid wedge = extrude(outlineOf({line("1", -5, 20, 45, 20), line("2", 45, 20, 45, 70), line("3", 45, 70, -5, 20)}),
                              {gp_Ax3(gp_Pnt(0, 30, 0), gp_Dir(0, -1, 0), gp_Dir(1, 0, 0))}, {Extent::Length, 50}, nullptr, 1);
  const Solid slant = to(wedge, {10, 0, 35});  // z = x + 25
  EXPECT_NEAR(vol(slant), 200 * 35, 1e-5);
  EXPECT_EQ(names(slant), (std::vector<std::string>{"2/1", "2/2", "2/3", "2/4", "2/end", "2/start"}));
  // A cylinder along X: its lower half is z = 50 - sqrt(400 - (y - 5)^2).
  const Solid pipe = extrude(outlineOf({circle("1", 5, 50, 20)}), {gp_Ax3(gp_Pnt(-10, 0, 0), gp_Dir(1, 0, 0), gp_Dir(0, 1, 0))},
                             {Extent::Length, 60}, nullptr, 1);
  const Solid round = to(pipe, {10, 5, 30});
  const double under = 50 * 10 - (5 * std::sqrt(375) + 400 * std::asin(0.25));
  EXPECT_NEAR(vol(round), under * 20, 1e-3);
  EXPECT_EQ(round.unnamed(), 0u);
  EXPECT_EQ(failure([&] { to(body, {5, 5, 40}, 60); }), "the face it goes up to isn't in front of the sketch");
  EXPECT_NEAR(vol(to(body, {5, 5, 40}, 60, true)), 4000, 1e-6);
}

TEST(Revolve, AnglesAndSides) {
  const gp_Ax1 y(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0));
  const ProfileOn off = outlineOf(rect(10, 0, 20, 5));
  const Solid full = revolve(off, level(0), y, 360, false, false, 4);
  EXPECT_NEAR(vol(full), kPi * 300 * 5, 1e-5);
  EXPECT_EQ(names(full), (std::vector<std::string>{"4/1", "4/2", "4/3", "4/4"}));
  const Solid part = revolve(off, level(0), y, 90, false, false, 4);
  EXPECT_NEAR(vol(part), kPi * 300 * 5 / 4, 1e-5);
  EXPECT_EQ(names(part).size(), 6u);
  EXPECT_FALSE(through(part, TopAbs_FACE, {{0, 2.5, -15}}).empty());
  EXPECT_FALSE(through(revolve(off, level(0), y, 90, false, true, 4), TopAbs_FACE, {{0, 2.5, 15}}).empty());
  const double a = std::sqrt(0.5) * 15;
  EXPECT_EQ(through(revolve(off, level(0), y, 90, true, false, 4), TopAbs_FACE, {{a, 2.5, a}, {a, 2.5, -a}}).size(), 2u);
  // On the axis is fine, across it isn't.
  EXPECT_NEAR(vol(revolve(outlineOf(rect(0, 0, 10, 5)), level(0), y, 360, false, false, 4)), kPi * 500, 1e-5);
  EXPECT_EQ(failure([&] { revolve(outlineOf(rect(-5, 0, 10, 5)), level(0), y, 360, false, false, 4); }),
            "the outline crosses the line it turns about");
}

TEST(Combine, AddCutKeep) {
  const Solid a = boxAt(0, 0, 0, 20, 20, 20, 1), b = boxAt(10, 0, 0, 40, 20, 20, 2);
  const Solid sum = combine(a, b, Result::Add, 3);
  EXPECT_NEAR(vol(sum), 40 * 20 * 20, 1e-6);
  EXPECT_EQ(sum.faces().Extent(), 6);  // merged where they are flush
  const auto front = through(sum, TopAbs_FACE, {{5, 0, 5}}).at(0);
  EXPECT_EQ(sum.namesOf(front).size(), 2u);  // and known by both names
  EXPECT_EQ(sum.find({"face", 0, "2/1", {}, {}}).shapes.size(), 1u);
  EXPECT_EQ(sum.find({"face", 0, "1/1", {}, {}}).shapes.size(), 1u);
  EXPECT_NEAR(vol(combine(a, b, Result::Cut, 3)), 10 * 20 * 20, 1e-6);
  EXPECT_NEAR(vol(combine(a, b, Result::Keep, 3)), 10 * 20 * 20, 1e-6);
  EXPECT_NEAR(vol(a), 8000, 1e-6);  // the inputs aren't touched
  const Solid apart = boxAt(100, 0, 0, 110, 10, 10, 2);
  EXPECT_EQ(failure([&] { combine(a, apart, Result::Cut, 3); }), "there is nothing to cut: it doesn't reach the body");
  EXPECT_EQ(failure([&] { combine(a, apart, Result::Keep, 3); }), "the solids don't overlap");
  EXPECT_EQ(failure([&] { combine(a, boxAt(-1, -1, -1, 30, 30, 30, 2), Result::Cut, 3); }), "nothing would be left of the body");
  EXPECT_EQ(subShapes(combine(a, apart, Result::Add, 3).shape(), TopAbs_SOLID).Extent(), 2);
}

// A circle and a rectangle that overlap leave two pieces that touch along two lines.
TEST(Combine, SolidsThatTouch) {
  auto c = rect(5, -20, 20, -10);
  c.push_back(circle("5", 25, -30, 20));
  const Solid two = raise(c, -9, 38, 1);
  ASSERT_EQ(subShapes(two.shape(), TopAbs_SOLID).Extent(), 2);
  const auto under = [](double x) { return (x * std::sqrt(400 - x * x) + 400 * std::asin(x / 20)) / 2; };
  const double both = under(std::sqrt(300)) - under(5) - 10 * (std::sqrt(300) - 5);
  EXPECT_NEAR(vol(two), (400 * kPi + 150 - 2 * both) * 38, 1e-3);
  // A tool like that too, flush with a side: it takes 33 mm of the height up to x = 10, then 24 mm.
  auto t = rect(-5, -20, 50, 15);
  t.push_back(line("5", -40, 10, 10, 10));
  t.push_back(line("6", 10, 10, 10, 30));
  t.push_back(line("7", 10, 30, -40, 30));
  t.push_back(line("8", -40, 30, -40, 10));
  const Frame side{gp_Ax3(gp_Pnt(0, -20, 0), gp_Dir(0, -1, 0), gp_Dir(1, 0, 0))};
  const Solid tool = extrude(outlineOf(t), side, {Extent::Length, 38, true}, nullptr, 2);
  ASSERT_EQ(subShapes(tool.shape(), TopAbs_SOLID).Extent(), 2);
  const auto cap = [&](double a, double b) { return under(b) - under(a) - 10 * (b - a); };  // of the circle, above y = -20
  const double end = std::sqrt(300);
  const double gone = 33 * (50 - cap(-end, -15)) + 24 * (100 - cap(-15, -5) + cap(-5, end));
  const Solid left = combine(two, tool, Result::Cut, 3), kept = combine(two, tool, Result::Keep, 3);
  EXPECT_NEAR(vol(left), vol(two) - gone, 1e-3);
  EXPECT_NEAR(left.volume(), vol(two) - gone, 1e-3);
  EXPECT_NEAR(vol(kept), gone, 1e-3);
}

TEST(Edges, RoundAndChamfer) {
  const Solid a = boxAt(0, 0, 0, 20, 20, 20, 1);
  const auto e = through(a, TopAbs_EDGE, {{0, 0, 10}});
  EXPECT_NEAR(vol(fillet(a, e, 4, 2)), 8000 - (16 - 4 * kPi) * 20, 1e-6);
  const Solid c = chamfer(a, e, 4, 2);
  EXPECT_NEAR(vol(c), 8000 - 8 * 20, 1e-6);
  EXPECT_EQ(c.name(through(c, TopAbs_FACE, {{2, 2, 10}}).at(0)), "2<1/1&1/4>");
  const auto all = [&] {
    Shapes_ s;
    for (int i = 1; i <= a.edges().Extent(); ++i) s.push_back(a.edges()(i));
    return s;
  }();
  const Solid ball = fillet(a, all, 4, 2);  // corners are named after the three edges' vertex
  EXPECT_EQ(ball.unnamed(), 0u);
  EXPECT_EQ(ball.faces().Extent(), 6 + 12 + 8);
  EXPECT_NEAR(vol(ball), 12 * 12 * 12 + 6 * 144 * 4 + 12 * 12 * 4 * kPi + 4.0 / 3 * kPi * 64, 1e-4);
}

TEST(Edges, SayWhichOnesFail) {
  const Solid a = combine(boxAt(0, 0, 0, 50, 50, 5, 1), boxAt(0, 0, 0, 50, 5, 50, 2), Result::Add, 2);
  // 8 mm fits the vertical edge of the wall's end no better than the thin plate's rim.
  const auto edges = through(a, TopAbs_EDGE, {{25, 5, 5}, {50, 30, 5}});
  ASSERT_EQ(edges.size(), 2u);
  EXPECT_NEAR(vol(fillet(a, {edges[0]}, 8, 3)) - vol(a), (64 - 16 * kPi) * 50, 1e-5);  // inside corner: adds
  try {
    fillet(a, edges, 8, 3);
    FAIL();
  } catch (const EdgeError& e) {
    EXPECT_EQ(e.edges(), std::vector<size_t>{1});
    EXPECT_STREQ(e.what(), "1 of the 2 edges can't be rounded by 8 mm");
  }
  EXPECT_EQ(failure([&] { fillet(a, {edges[1]}, 8, 3); }), "the edge can't be rounded by 8 mm");
}

TEST(Shell, WallsAreAsThickAsAsked) {
  // Every combination the spike measured, on fewer sizes: rounded uprights, a rounded rim, both,
  // walls thinner, equal to and thicker than the roundings.
  for (int mode = 0; mode < 3; ++mode) {
    for (const double r : {1.0, 3.0, 6.0}) {
      for (const double t : {0.8, 3.0, 6.0, 8.0}) {
        Solid n = boxAt(0, 0, 0, 120, 80, 40, 1);
        std::vector<gp_Pnt> at{{0, 0, 5}, {120, 0, 5}, {0, 80, 5}, {120, 80, 5}};
        if (mode == 1) at.insert(at.end(), {{60, 0, 0}, {120, 40, 0}, {60, 80, 0}, {0, 40, 0}});
        n = fillet(n, through(n, TopAbs_EDGE, at), r, 2);
        if (mode == 2) n = fillet(n, through(n, TopAbs_EDGE, {{60, 0, 0}}), r / 2, 3);
        const double solid = vol(n);
        SCOPED_TRACE(testing::Message() << "mode " << mode << " r " << r << " t " << t);
        const Solid s = shell(n, through(n, TopAbs_FACE, {{60, 40, 40}}), t, 4);
        EXPECT_EQ(s.unnamed(), 0u);
        EXPECT_EQ(through(s, TopAbs_FACE, {{60, 40, t}}).size(), 1u);
        EXPECT_EQ(through(s, TopAbs_FACE, {{t, 40, 25}}).size(), 1u);
        if (mode == 0) {
          const double q = std::max(0.0, r - t), inner = (120 - 2 * t) * (80 - 2 * t) - (4 - kPi) * q * q;
          EXPECT_NEAR(vol(s), solid - inner * (40 - t), 1e-3);
        } else {
          EXPECT_LT(vol(s), solid);
        }
      }
    }
  }
  // A notch in the rim: OCCT with sharp corners returns this one as it was, without an error.
  const Solid notched = combine(boxAt(0, 0, 0, 120, 80, 40, 1), boxAt(50, -5, 28, 70, 30, 50, 2), Result::Cut, 2);
  const Solid s = shell(notched, through(notched, TopAbs_FACE, {{60, 45, 40}}), 2, 3);
  const double sharp = vol(notched) - (116 * 76 * 38 - 24 * 30 * 14);
  EXPECT_LE(vol(s), sharp + 1e-3);
  EXPECT_GT(vol(s), sharp - 100);  // less the rounding of the walls around the notch
  const Solid a = boxAt(0, 0, 0, 20, 20, 20, 1);
  EXPECT_EQ(failure([&] { shell(a, through(a, TopAbs_FACE, {{5, 5, 20}}), 15, 2); }), "walls of 15 mm can't be made here");
}

TEST(Features, CanBeCancelled) {
  Progress p;
  p.cancel();
  const Solid a = boxAt(0, 0, 0, 20, 20, 20, 1), b = boxAt(10, 0, 0, 40, 20, 20, 2);
  try {
    combine(a, b, Result::Add, 3, &p);
    FAIL();
  } catch (const Error& e) {
    EXPECT_EQ(e.kind(), ErrorKind::Cancelled);
  }
}
