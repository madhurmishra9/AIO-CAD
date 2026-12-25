// SPDX-License-Identifier: GPL-3.0-or-later
// Parts put together by their mates.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

#include "solver/mates.h"

using namespace aiocad::solver;

namespace {

using Kind = Mate::Kind;
constexpr double kSize = 100;

double maxMisfit(const std::vector<Mate>& mates, const std::vector<Place>& at) {
  double worst = 0;
  for (const Mate& m : mates) worst = std::max(worst, misfit(m, at[m.a.part], at[m.b.part], kSize));
  return worst;
}

Place random(std::mt19937& rng, double way = 200) {
  std::uniform_real_distribution<double> u(-1, 1);
  Place p;
  double n = 0;
  do {
    n = 0;
    for (double& q : p.turn) q = u(rng), n += q * q;
  } while (n > 1 || n < 0.01);
  for (double& q : p.turn) q /= std::sqrt(n);
  for (double& x : p.at) x = way * u(rng);
  return p;
}

// A cover of 100 x 60 x 5 on a box whose top is at z = 40: its lower face on the top, two bolt holes.
std::vector<Mate> cover(double height = 40) {
  return {{Kind::Against, {0, {50, 30, height}, {0, 0, 1}}, {1, {50, 30, 0}, {0, 0, -1}}},
          {Kind::Axis, {0, {5, 5, 40}, {0, 0, 1}}, {1, {5, 5, 0}, {0, 0, 1}}},
          {Kind::Axis, {0, {95, 55, 40}, {0, 0, 1}}, {1, {95, 55, 0}, {0, 0, 1}}}};
}

}  // namespace

TEST(Mates, ACoverGoesOnItsBoxFromAnywhere) {
  std::mt19937 rng(7);
  for (int i = 0; i < 300; ++i) {
    const Assembled r = assemble({{{}, true}, {random(rng)}}, cover(), kSize);
    EXPECT_EQ(r.holds, (std::vector<bool>{true, true, true})) << i;
    EXPECT_LT(maxMisfit(cover(), r.places), 1e-6) << i;
    for (size_t k = 0; k < 3; ++k) EXPECT_NEAR(r.places[1].at[k], k == 2 ? 40 : 0, 1e-6) << i;
    EXPECT_EQ(r.freedom, (std::vector<int>{0, 0}));
    // It stays exactly there.
    EXPECT_EQ(assemble({{{}, true}, {r.places[1]}}, cover(), kSize).places, r.places);
  }
}

TEST(Mates, WhatCanStillMove) {
  std::mt19937 rng(1);
  const auto all = cover();
  const Place start = random(rng);
  EXPECT_EQ(assemble({{{}, true}, {start}}, {}, kSize).freedom[1], 6);
  EXPECT_EQ(assemble({{{}, true}, {start}}, {all[0]}, kSize).freedom[1], 3);          // slides and turns
  EXPECT_EQ(assemble({{{}, true}, {start}}, {all[0], all[1]}, kSize).freedom[1], 1);  // turns about the bolt
  EXPECT_EQ(assemble({{{}, true}, {start}}, {all[1]}, kSize).freedom[1], 2);
  // Nothing fixed: both move as one.
  const Assembled r = assemble({{{}}, {start}}, all, kSize);
  EXPECT_LT(maxMisfit(all, r.places), 1e-6);
  EXPECT_EQ(r.freedom, (std::vector<int>{6, 6}));
}

TEST(Mates, OffsetsAndFlips) {
  std::mt19937 rng(2);
  const Place start = random(rng);
  const auto z = [&](Mate m) {
    const Assembled r = assemble({{{}, true}, {start}}, {m}, kSize);
    EXPECT_TRUE(r.holds[0]);
    const V3 at = toWorld(r.places[1], m.b.point), up = turned(r.places[1], m.b.direction);
    return std::pair{at[2], up[2]};
  };
  const Mate face{Kind::Against, {0, {0, 0, 10}, {0, 0, 1}}, {1, {1, 2, 3}, {1, 0, 0}}, 4};
  EXPECT_NEAR(z(face).first, 14, 1e-6);
  EXPECT_NEAR(z(face).second, -1, 1e-9);
  Mate level = face;
  level.kind = Kind::Level, level.offset = -4;
  EXPECT_NEAR(z(level).first, 6, 1e-6);
  EXPECT_NEAR(z(level).second, 1, 1e-9);
  level.flip = true;
  EXPECT_NEAR(z(level).second, -1, 1e-9);
  Mate axis = face;
  axis.kind = Kind::Axis;
  EXPECT_NEAR(z(axis).second, 1, 1e-9);
  axis.flip = true;
  EXPECT_NEAR(z(axis).second, -1, 1e-9);
}

// A mate that can't hold with the ones before it is named, and the others hold.
TEST(Mates, OneThatCantHold) {
  std::mt19937 rng(3);
  auto mates = cover();
  mates.push_back({Kind::Axis, {0, {50, 30, 40}, {0, 0, 1}}, {1, {51, 30, 0}, {0, 0, 1}}});  // 1 mm beside
  mates.push_back({Kind::Against, {0, {0, 0, 0}, {0, 1, 0}}, {1, {0, 0, 0}, {0, -1, 0}}});
  for (int i = 0; i < 20; ++i) {
    const Assembled r = assemble({{{}, true}, {random(rng)}}, mates, kSize);
    EXPECT_EQ(r.holds, (std::vector<bool>{true, true, true, false, true}));
    EXPECT_NEAR(r.places[1].at[2], 40, 1e-6);
  }
  // Holes that are off by rounding still fit.
  auto rounded = cover();
  rounded[2].b.point = {95.00002, 55, 0};
  const Assembled r = assemble({{{}, true}, {random(rng)}}, rounded, kSize);
  EXPECT_EQ(r.holds, (std::vector<bool>{true, true, true}));
  EXPECT_EQ(assemble({{{}, true}, {r.places[1]}}, rounded, kSize).places, r.places);
  // Between fixed parts nothing moves.
  const Assembled fixed = assemble({{{}, true}, {{{0, 0, 40}}, true}}, mates, kSize);
  EXPECT_EQ(fixed.holds, (std::vector<bool>{true, true, true, false, true}));
}

TEST(Mates, WhatIsHeldStaysAndTheOthersFollow) {
  // Two bars end to end, joined face to face; the second is dragged sideways and up.
  const std::vector<Mate> joint{{Kind::Against, {0, {50, 0, 0}, {1, 0, 0}}, {1, {0, 0, 0}, {-1, 0, 0}}},
                                {Kind::Axis, {0, {0, 0, 0}, {1, 0, 0}}, {1, {0, 0, 0}, {1, 0, 0}}}};
  const Assembled r = assemble({{{}}, {{{60, 5, 0}}, false, true}}, joint, kSize);
  EXPECT_LT(maxMisfit(joint, r.places), 1e-6);
  EXPECT_NEAR(r.places[1].at[0], 60, 0.02);
  EXPECT_NEAR(r.places[1].at[1], 5, 0.02);
  EXPECT_NEAR(r.places[0].at[0], 10, 0.02);
}

TEST(Mates, PulledAsFarAsTheyGo) {
  std::mt19937 rng(9);
  // Loose: it shifts and doesn't turn.
  const Place start = random(rng);
  auto at = pull({{{}, true}, {start}}, {}, 1, {5, 0, 0}, {100, 200, 300}, kSize);
  EXPECT_EQ(at[1].turn, start.turn);
  EXPECT_NEAR(toWorld(at[1], {5, 0, 0})[1], 200, 1e-9);
  // On a face: it slides there.
  const auto all = cover();
  const Place on{{0, 0, 40}};
  at = pull({{{}, true}, {on}}, {all[0]}, 1, {10, 10, 5}, {60, 70, 500}, kSize);
  EXPECT_NEAR(at[1].at[0], 50, 0.1);
  EXPECT_NEAR(at[1].at[1], 60, 0.1);
  EXPECT_NEAR(at[1].at[2], 40, 1e-6);
  EXPECT_NEAR(at[1].turn[3], 1, 1e-4);
  // On a hinge: it turns, all the way round in steps.
  const std::vector<Mate> hinge{all[0], all[1]};
  Place p = on;
  for (int k = 1; k <= 36; ++k) {
    const double a = k * std::numbers::pi / 18;
    p = pull({{{}, true}, {p}}, hinge, 1, {55, 5, 0}, {5 + 80 * std::cos(a), 5 + 80 * std::sin(a), 90}, kSize)[1];
    EXPECT_LT(maxMisfit(hinge, {{}, p}), 1e-6);
    EXPECT_NEAR(toWorld(p, {55, 5, 0})[0], 5 + 50 * std::cos(a), 0.05) << k;
    EXPECT_NEAR(toWorld(p, {55, 5, 0})[1], 5 + 50 * std::sin(a), 0.05) << k;
  }
  // Held on all sides, or fixed: it stays.
  EXPECT_NEAR(pull({{{}, true}, {on}}, all, 1, {0, 0, 0}, {100, 0, 0}, kSize)[1].at[0], 0, 1e-6);
  EXPECT_EQ(pull({{{}, true}, {on, true}}, {}, 1, {0, 0, 0}, {100, 0, 0}, kSize)[1], on);
  // Joined to a loose one, both go.
  at = pull({{{}}, {on}}, all, 1, {0, 0, 0}, {100, 0, 40}, kSize);
  EXPECT_NEAR(at[0].at[0], 100, 0.1);
  EXPECT_LT(maxMisfit(all, at), 1e-6);
}

// A chain of parts, closed to a ring by its last mates: hinges at the corners of a polygon.
TEST(Mates, ARingOfTwelve) {
  constexpr int n = 12;
  std::vector<MatePart> parts;
  std::vector<Mate> mates;
  const double side = 50, turn = 2 * std::numbers::pi / n, r = side / 2 / std::sin(turn / 2);
  std::mt19937 rng(4);
  std::uniform_real_distribution<double> u(-1, 1);
  for (int i = 0; i < n; ++i) {
    // Roughly in place.
    const double a = i * turn, dir = a + turn / 2 + std::numbers::pi / 2;
    parts.push_back({{{r * std::cos(a) + 3 * u(rng), r * std::sin(a) + 3 * u(rng), 3 * u(rng)}, {0, 0, std::sin(dir / 2), std::cos(dir / 2)}}, i == 0});
    const size_t next = size_t((i + 1) % n);
    mates.push_back({Kind::Axis, {size_t(i), {side, 0, 0}, {0, 0, 1}}, {next, {0, 0, 0}, {0, 0, 1}}});
    mates.push_back({Kind::Level, {size_t(i), {0, 0, 5}, {0, 0, 1}}, {next, {0, 0, 5}, {0, 0, 1}}});
  }
  const Assembled out = assemble(parts, mates, kSize);
  EXPECT_LT(maxMisfit(mates, out.places), 1e-6);
  EXPECT_TRUE(std::all_of(out.holds.begin(), out.holds.end(), [](bool b) { return b; }));
  EXPECT_EQ(out.freedom[0], 0);
  EXPECT_EQ(out.freedom[6], 3);  // within its plane
}

// Nonsense must end, with numbers.
TEST(Mates, RandomOnesEnd) {
  std::mt19937 rng(5);
  std::uniform_int_distribution<int> kind(0, 2), part(0, 3), coin(0, 1);
  std::uniform_real_distribution<double> u(-1, 1);
  for (int i = 0; i < 300; ++i) {
    std::vector<MatePart> parts;
    for (int k = 0; k < 4; ++k) parts.push_back({random(rng), coin(rng) == 1 && k < 2, coin(rng) == 1});
    std::vector<Mate> mates;
    for (int k = 0; k < 6; ++k) {
      Mate m;
      m.kind = Kind(kind(rng));
      m.a.part = size_t(part(rng));
      do m.b.part = size_t(part(rng));
      while (m.b.part == m.a.part);
      for (MateSide* s : {&m.a, &m.b}) {
        s->point = {50 * u(rng), 50 * u(rng), 50 * u(rng)};
        const Place p = random(rng);
        s->direction = turned(p, {0, 0, 1});
      }
      m.offset = 20 * u(rng), m.flip = coin(rng) == 1;
      mates.push_back(m);
    }
    const Assembled r = assemble(parts, mates, kSize);
    for (size_t k = 0; k < mates.size(); ++k) {
      const double off = misfit(mates[k], r.places[mates[k].a.part], r.places[mates[k].b.part], kSize);
      ASSERT_TRUE(std::isfinite(off));
      if (r.holds[k]) EXPECT_LT(off, 1e-4);
    }
    for (size_t k = 0; k < parts.size(); ++k) {
      if (parts[k].fixed) EXPECT_EQ(r.places[k], parts[k].place);
    }
  }
}
