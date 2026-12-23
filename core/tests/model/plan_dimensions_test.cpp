// SPDX-License-Identifier: GPL-3.0-or-later
// Automatic plan dimensions on buildings that aren't a rectangle, and typing into them (G32).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <string>
#include <vector>

#include "document/document.h"
#include "document/geometry.h"
#include "error.h"
#include "plan/dimensions.h"

using namespace aiocad;
using namespace aiocad::plan;
using doc::EntityId;
using geom2d::dot;

namespace {

struct House {
  doc::Document d;

  template <class F>
  void edit(F&& f) {
    d.begin("edit");
    try {
      f();
    } catch (...) {
      d.abort();
      throw;
    }
    d.commit();
  }
  EntityId wall(Vec2 a, Vec2 b, double thickness = 230) {
    EntityId id = 0;
    edit([&] {
      id = d.create("wall");
      d.set(id, "start", doc::pointOf(a));
      d.set(id, "end", doc::pointOf(b));
      d.set(id, "thickness", thickness);
    });
    return id;
  }
  std::vector<EntityId> loop(const std::vector<Vec2>& p) {
    std::vector<EntityId> out;
    for (size_t i = 0; i < p.size(); ++i) out.push_back(wall(p[i], p[(i + 1) % p.size()]));
    return out;
  }
  EntityId opening(EntityId wall, double offset, double width = 900) {
    EntityId id = 0;
    edit([&] {
      id = d.create("opening");
      d.set(id, "wall", doc::Ref{wall});
      d.set(id, "offset", offset);
      d.set(id, "width", width);
    });
    return id;
  }
  double number(EntityId id, const char* p) const { return std::get<double>(d.get(id)->props.at(p)); }
  Vec2 point(EntityId id, const char* p) const { return doc::vec(std::get<doc::Point>(d.get(id)->props.at(p))); }
  std::vector<AutoDimension> dims() const { return autoDimensions(d); }
  void type(const AutoDimension& a, double value, bool from = false) {
    edit([&] { setDimension(d, a, value, from); });
  }
};

struct Placed {
  double from, to, line;  // along the string, and outward
};
// The dimensions whose lines are on the outside facing `out`, in order.
std::vector<Placed> facing(const std::vector<AutoDimension>& dims, Vec2 out) {
  std::vector<Placed> r;
  for (const auto& d : dims) {
    const auto& p = std::get<doc::Points>(d.entity.props.at("points"));
    const Vec2 u = geom2d::polar(std::get<double>(d.entity.props.at("rotation")) * doc::kDegToRad);
    if (std::abs(dot(u, out)) > 1e-9) continue;
    const Vec2 a{p[0].x, p[0].y}, b{p[1].x, p[1].y}, on{p[2].x, p[2].y};
    if (dot(on - a, out) <= 0) continue;
    r.push_back({dot(a, u), dot(b, u), dot(on, out)});
  }
  return r;
}

const AutoDimension& find(const std::vector<AutoDimension>& dims, double value, double rotation = 0) {
  for (const auto& d : dims) {
    if (std::abs(d.value - value) < 1e-3 && std::abs(std::get<double>(d.entity.props.at("rotation")) - rotation) < 1e-9) return d;
  }
  ADD_FAILURE() << "no dimension of " << value;
  static const AutoDimension none;
  return none;
}

// Do two dimension lines cross or lie on each other?
bool clash(const AutoDimension& a, const AutoDimension& b) {
  const auto ends = [](const AutoDimension& d) {
    const auto& p = std::get<doc::Points>(d.entity.props.at("points"));
    const Vec2 u = geom2d::polar(std::get<double>(d.entity.props.at("rotation")) * doc::kDegToRad), n = geom2d::perp(u);
    const Vec2 on{p[2].x, p[2].y};
    const auto foot = [&](Vec2 q) { return u * dot(q, u) + n * dot(on, n); };
    return std::pair{foot({p[0].x, p[0].y}), foot({p[1].x, p[1].y})};
  };
  const auto [a0, a1] = ends(a);
  const auto [b0, b1] = ends(b);
  const Vec2 r = a1 - a0, s = b1 - b0;
  const double den = geom2d::cross(r, s);
  if (std::abs(den) < 1e-6 * geom2d::norm(r) * geom2d::norm(s)) {
    if (std::abs(geom2d::cross(b0 - a0, geom2d::unit(r))) > 1) return false;
    const double l = geom2d::norm(r), t0 = dot(b0 - a0, r) / l, t1 = dot(b1 - a0, r) / l;
    return std::min(l, std::max(t0, t1)) - std::max(0.0, std::min(t0, t1)) > 1;
  }
  const double t = geom2d::cross(b0 - a0, s) / den, u = geom2d::cross(b0 - a0, r) / den;
  return t > 1e-9 && t < 1 - 1e-9 && u > 1e-9 && u < 1 - 1e-9;
}

void expectNoClashes(const std::vector<AutoDimension>& dims) {
  for (size_t i = 0; i < dims.size(); ++i) {
    for (size_t j = i + 1; j < dims.size(); ++j) EXPECT_FALSE(clash(dims[i], dims[j])) << i << " and " << j;
  }
}

}  // namespace

TEST(PlanDimensions, AnLShapeHasTheInnerCornerOnItsStrings) {
  House h;
  h.loop({{0, 0}, {8000, 0}, {8000, 3000}, {5000, 3000}, {5000, 7000}, {0, 7000}});
  const auto dims = h.dims();
  expectNoClashes(dims);
  // Right: the two faces one above the other on one line (each with its walls), each one's
  // length, and the whole height outside both.
  const auto right = facing(dims, {1, 0});
  ASSERT_FALSE(right.empty());
  EXPECT_TRUE(std::any_of(right.begin(), right.end(), [](const Placed& p) { return std::abs(p.from + 115) < 1e-6 && std::abs(p.to - 3115) < 1e-6; }));
  EXPECT_TRUE(std::any_of(right.begin(), right.end(), [](const Placed& p) { return std::abs(p.from - 3115) < 1e-6 && std::abs(p.to - 7115) < 1e-6; }));
  const auto& last = *std::max_element(right.begin(), right.end(), [](auto& a, auto& b) { return a.line < b.line; });
  EXPECT_NEAR(last.from, -115, 1e-6);
  EXPECT_NEAR(last.to, 7115, 1e-6);
  // Left: one face, so its own length is the whole.
  const auto left = facing(dims, {-1, 0});
  EXPECT_EQ(std::count_if(left.begin(), left.end(), [](const Placed& p) { return std::abs(p.to - p.from - 7230) < 1e-6; }), 1);
}

TEST(PlanDimensions, ATurnedBuildingReadsAsAStraightOne) {
  const std::vector<Vec2> shape{{0, 0}, {8000, 0}, {8000, 3000}, {5000, 3000}, {5000, 7000}, {0, 7000}};
  House straight, turned;
  straight.loop(shape);
  std::vector<Vec2> r;
  for (Vec2 p : shape) r.push_back({p.x * std::cos(0.5) - p.y * std::sin(0.5), p.x * std::sin(0.5) + p.y * std::cos(0.5)});
  turned.loop(r);
  std::vector<double> a, b;
  for (const auto& d : straight.dims()) a.push_back(std::round(d.value * 100));
  for (const auto& d : turned.dims()) b.push_back(std::round(d.value * 100));
  std::sort(a.begin(), a.end());
  std::sort(b.begin(), b.end());
  EXPECT_EQ(a, b);
  expectNoClashes(turned.dims());
}

TEST(PlanDimensions, AnAngledWallHasItsOwnString) {
  House h;
  h.loop({{0, 0}, {8000, 0}, {8000, 4000}, {5000, 7000}, {0, 7000}});
  const auto dims = h.dims();
  expectNoClashes(dims);
  const double s = std::sqrt(0.5);
  const auto angled = facing(dims, {s, s});
  EXPECT_FALSE(angled.empty());
  // The whole width and height are there too.
  find(dims, 8230);
  find(dims, 7230, 90);
}

TEST(PlanDimensions, RecessesWithRoomAreDimensionedInside) {
  House h;
  // A U: the recess is 4 m wide, and its left and right faces look at each other.
  h.loop({{0, 0}, {12000, 0}, {12000, 6000}, {8000, 6000}, {8000, 3000}, {4000, 3000}, {4000, 6000}, {0, 6000}});
  const auto dims = h.dims();
  expectNoClashes(dims);
  EXPECT_TRUE(std::any_of(dims.begin(), dims.end(), [](const AutoDimension& d) {
    const auto& p = std::get<doc::Points>(d.entity.props.at("points"));
    return p[2].x > 4115 && p[2].x < 7885 && std::get<double>(d.entity.props.at("rotation")) == 90;
  }));
  // A recess too narrow for a string has none in it.
  House n;
  n.loop({{0, 0}, {12000, 0}, {12000, 6000}, {6500, 6000}, {6500, 3000}, {5500, 3000}, {5500, 6000}, {0, 6000}});
  for (const auto& d : n.dims()) {
    const auto& p = std::get<doc::Points>(d.entity.props.at("points"));
    EXPECT_FALSE(p[2].y > 100 && p[2].y < 5900 && p[2].x > 5615 && p[2].x < 6385);
  }
}

TEST(PlanDimensions, ShortLengthsRaiseTheirText) {
  House h;
  const auto w = h.loop({{0, 0}, {8000, 0}, {8000, 5000}, {0, 5000}});
  h.wall({4000, 0}, {4000, 5000}, 115);
  h.wall({4300, 0}, {4300, 5000}, 115);
  int raised = 0, rows = 0;
  for (const auto& d : h.dims()) {
    const auto row = d.entity.props.find("text_row");
    EXPECT_EQ(row != d.entity.props.end(), d.value < 400) << d.value;
    if (row == d.entity.props.end()) continue;
    ++raised;
    rows = std::max(rows, int(std::get<int64_t>(row->second)));
  }
  EXPECT_GT(raised, 0);
  EXPECT_GE(rows, 2);  // 115, 185 and 115 side by side don't share a row
}

TEST(PlanDimensions, PickedOnLineAndText) {
  House h;
  h.loop({{0, 0}, {8000, 0}, {8000, 5000}, {0, 5000}});
  const auto dims = h.dims();
  const doc::Entity settings = *h.d.get(doc::kDocumentEntity);
  const auto style = planDimStyle(&settings);
  const auto at = dimensionAt(dims, style, {4000, -1115 + 100}, 50);
  ASSERT_TRUE(at);
  EXPECT_NEAR(dims[*at].value, 7770, 1e-6);
  const auto whole = dimensionAt(dims, style, {4000, -2140}, 50);
  ASSERT_TRUE(whole);
  EXPECT_NEAR(dims[*whole].value, 8230, 1e-6);
  // The corner's 230, below its line.
  const auto corner = dimensionAt(dims, style, {0, -1115 - 400}, 50);
  ASSERT_TRUE(corner);
  EXPECT_NEAR(dims[*corner].value, 230, 1e-6);
  EXPECT_FALSE(dimensionAt(dims, style, {4000, 2500}, 50));
  h.edit([&] { h.d.set(doc::kDocumentEntity, "auto_dimensions", false); });
  EXPECT_TRUE(h.dims().empty());
}

TEST(PlanDimensions, TypingALengthMovesTheFarWall) {
  House h;
  const auto w = h.loop({{0, 0}, {8000, 0}, {8000, 5000}, {0, 5000}});
  const EntityId inner = h.wall({4000, 0}, {4000, 5000}, 115);
  const EntityId nearLeft = h.opening(w[0], 1000), nearRight = h.opening(w[0], 7000), side = h.opening(w[1], 2000);
  h.type(find(h.dims(), 8230), 9230);
  EXPECT_EQ(h.point(w[0], "end"), (Vec2{9000, 0}));
  EXPECT_EQ(h.point(w[1], "start"), (Vec2{9000, 0}));
  EXPECT_EQ(h.point(w[1], "end"), (Vec2{9000, 5000}));
  EXPECT_EQ(h.point(w[2], "start"), (Vec2{9000, 5000}));
  EXPECT_EQ(h.point(inner, "start"), (Vec2{4000, 0}));
  // Openings keep their distance from the nearer corner; the one on the moved wall went with it.
  EXPECT_NEAR(h.number(nearLeft, "offset"), 1000, 1e-9);
  EXPECT_NEAR(h.number(nearRight, "offset"), 8000, 1e-9);
  EXPECT_NEAR(h.number(side, "offset"), 2000, 1e-9);
  find(h.dims(), 9230);
  h.d.undo();  // one step
  EXPECT_EQ(h.point(w[1], "start"), (Vec2{8000, 0}));
  // The other way: the left wall moves.
  h.type(find(h.dims(), 8230), 9230, true);
  EXPECT_EQ(h.point(w[3], "start"), (Vec2{-1000, 5000}));
  EXPECT_EQ(h.point(w[0], "start"), (Vec2{-1000, 0}));
  EXPECT_EQ(h.point(w[1], "start"), (Vec2{8000, 0}));
  EXPECT_NEAR(h.number(nearLeft, "offset"), 1000, 1e-9);
  EXPECT_NEAR(h.number(nearRight, "offset"), 8000, 1e-9);
  // An inner wall, from the room's length: its ends stay on the outer walls.
  const auto dims = h.dims();
  const auto room = std::find_if(dims.begin(), dims.end(), [&](const AutoDimension& a) {
    return a.to.walls == std::vector<EntityId>{inner} && !a.from.walls.empty() && a.from.walls[0] == w[3];
  });
  ASSERT_NE(room, dims.end());
  EXPECT_NEAR(room->value, 4827.5, 1e-6);
  h.type(*room, 3000);
  EXPECT_NEAR(h.point(inner, "start").x, 4000 - 1827.5, 1e-9);
  EXPECT_NEAR(h.point(inner, "end").y, 5000, 1e-9);
}

TEST(PlanDimensions, TypingNextToOpeningsAndAcrossWalls) {
  House h;
  const auto w = h.loop({{0, 0}, {8000, 0}, {8000, 5000}, {0, 5000}});
  const EntityId door = h.opening(w[0], 2000), window = h.opening(w[2], 2000, 1800);  // the top wall runs leftward
  // Corner to door, then the door to the next corner: the door moves either way.
  EXPECT_EQ(editOf(find(h.dims(), 1435), false), DimEdit::Opening);
  h.type(find(h.dims(), 1435), 1000);
  EXPECT_NEAR(h.number(door, "offset"), 1565, 1e-9);
  h.type(find(h.dims(), 7885 - 2015), 5000);
  EXPECT_NEAR(h.number(door, "offset"), 7885 - 5000 - 450, 1e-9);
  EXPECT_EQ(editOf(find(h.dims(), 900), false), DimEdit::Width);
  h.type(find(h.dims(), 900), 1200);
  EXPECT_NEAR(h.number(door, "width"), 1200, 1e-9);
  find(h.dims(), 7885 - 5000 - 900 - 115);  // the left jamb stayed
  // On a wall drawn the other way, right to left.
  h.type(find(h.dims(), 1800), 2000);
  EXPECT_NEAR(h.number(window, "width"), 2000, 1e-9);
  EXPECT_NEAR(h.number(window, "offset"), 1900, 1e-9);  // its left jamb (at x = 5100) stayed
  // A wall's own thickness.
  const auto dims = h.dims();
  const auto end = std::find_if(dims.begin(), dims.end(), [&](const AutoDimension& a) { return std::abs(a.value - 230) < 1e-6; });
  ASSERT_NE(end, dims.end());
  EXPECT_EQ(editOf(*end, false), DimEdit::Thickness);
}

TEST(PlanDimensions, AngledWallsStretchAlongTheirLine) {
  House h;
  const auto w = h.loop({{0, 0}, {8000, 0}, {8000, 4000}, {5000, 7000}, {0, 7000}});
  h.type(find(h.dims(), 8230), 9230);
  // The right wall moved a metre; the 45° wall goes on in its own direction to meet it.
  EXPECT_NEAR(geom2d::dist(h.point(w[1], "end"), {9000, 3000}), 0, 1e-9);
  EXPECT_NEAR(geom2d::dist(h.point(w[2], "start"), {9000, 3000}), 0, 1e-9);
  EXPECT_NEAR(geom2d::dist(h.point(w[2], "end"), {5000, 7000}), 0, 1e-9);
  find(h.dims(), 9230);
}

TEST(PlanDimensions, RefusedWithTheReason) {
  House h;
  const auto w = h.loop({{0, 0}, {8000, 0}, {8000, 5000}, {0, 5000}});
  h.wall({4000, 0}, {4000, 5000}, 115);
  const EntityId door = h.opening(w[0], 2000);
  const auto revision = h.d.revision();
  const auto refused = [&](double from, double to, double rotation, const std::string& why) {
    try {
      h.type(find(h.dims(), from, rotation), to);
      ADD_FAILURE() << from << " to " << to << " was accepted";
    } catch (const Error& e) {
      EXPECT_NE(std::string(e.what()).find(why), std::string::npos) << e.what();
    }
    EXPECT_EQ(h.d.revision(), revision);
  };
  refused(8230, 3000, 0, "in the way");       // past the inner wall
  refused(8230, 0, 0, "more than 0");
  refused(1435, 3800, 0, "wouldn't fit");     // the door across the inner wall
  h.edit([&] { h.d.setExpression(door, "width", "450*2"); });
  try {
    h.type(find(h.dims(), 900), 1000);
    ADD_FAILURE();
  } catch (const Error& e) {
    EXPECT_NE(std::string(e.what()).find("computed from"), std::string::npos) << e.what();
  }
}

// On random L, T and U shaped buildings: no two strings clash, and typing any length that can be
// typed gives exactly that length, keeps every wall's direction, and leaves the outline closed.
TEST(PlanDimensions, RandomBuildings) {
  std::mt19937 rng(7);
  const auto pick = [&](double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng); };
  int typed = 0, refused = 0;
  for (int n = 0; n < 60; ++n) {
    const double a = pick(3000, 6000), b = pick(3000, 6000), c = pick(3000, 6000), p = pick(3000, 6000), q = pick(2500, 5000);
    std::vector<Vec2> shape;
    switch (n % 3) {
      case 0: shape = {{0, 0}, {a + b, 0}, {a + b, p}, {a, p}, {a, p + q}, {0, p + q}}; break;
      case 1: shape = {{0, 0}, {a + b + c, 0}, {a + b + c, p}, {a + b, p}, {a + b, p + q}, {a, p + q}, {a, p}, {0, p}}; break;
      default: shape = {{0, 0}, {a + b + c, 0}, {a + b + c, p + q}, {a + b, p + q}, {a + b, p}, {a, p}, {a, p + q}, {0, p + q}};
    }
    if (n % 2) {
      const double th = pick(0, 6);
      for (Vec2& v : shape) v = {v.x * std::cos(th) - v.y * std::sin(th), v.x * std::sin(th) + v.y * std::cos(th)};
    }
    House h;
    const auto w = h.loop(shape);
    h.opening(w[0], 1500);
    const auto dims = h.dims();
    expectNoClashes(dims);
    for (size_t i = 0; i < dims.size(); ++i) {
      const bool from = rng() % 2;
      if (editOf(dims[i], from) == DimEdit::None) continue;
      std::vector<Vec2> before;
      for (EntityId id : w) before.push_back(geom2d::unit(h.point(id, "end") - h.point(id, "start")));
      try {
        h.type(dims[i], dims[i].value + 200, from);
      } catch (const Error&) {
        ++refused;
        continue;
      }
      ++typed;
      const auto now = h.dims();
      EXPECT_TRUE(std::any_of(now.begin(), now.end(), [&](const AutoDimension& d) { return std::abs(d.value - dims[i].value - 200) < 1e-6; }))
          << n << ": " << dims[i].value << " kind " << int(editOf(dims[i], from)) << " from " << from;
      for (size_t k = 0; k < w.size(); ++k) {
        EXPECT_GT(dot(before[k], geom2d::unit(h.point(w[k], "end") - h.point(w[k], "start"))), 1 - 1e-12);
        EXPECT_LT(geom2d::dist(h.point(w[k], "end"), h.point(w[(k + 1) % w.size()], "start")), 1e-6);
      }
      h.d.undo();
    }
  }
  std::printf("%d lengths typed, %d refused\n", typed, refused);
  EXPECT_GT(typed, 600);
  EXPECT_LT(refused, typed / 10);
}
