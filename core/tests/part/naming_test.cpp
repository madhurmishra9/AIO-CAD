// SPDX-License-Identifier: GPL-3.0-or-later
// References to faces and edges survive edits to earlier features (ADR-012).
#include <gtest/gtest.h>

#include <functional>

#include "document/schema.h"
#include "document/shapes.h"
#include "part_test_util.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {

// An open enclosure: rounded corners, hollowed out, four screw bosses, a fan opening.
struct Params {
  double W = 120, D = 80, H = 40, r = 6, t = 2, inset = 12, bossR = 4, holeR = 1.5, bossH = 10, fanX = 0.5, fanR = 15;
  bool notch = false, cutCorner = false, fanFirst = false, turned = false, noFillet = false;
  int skipBoss = -1;
};
enum Step : EntityId { kBase = 1, kNotch = 2, kRound = 3, kShell = 4, kFan = 5, kBoss = 10, kHole = 20 };

gp_Pnt bossAt(const Params& p, int i, double z) {
  return {(i == 0 || i == 3) ? p.inset : p.W - p.inset, i < 2 ? p.inset : p.D - p.inset, z};
}

std::map<std::string, Solid> build(const Params& p) {
  std::map<std::string, Solid> st;
  std::vector<SketchCurve> o = rect(0, 0, p.W, p.D);
  if (p.cutCorner) {
    o = {line("1", 0, 0, p.W, 0), line("2", p.W, 0, p.W, p.D - 20), line("5", p.W, p.D - 20, p.W - 20, p.D),
         line("3", p.W - 20, p.D, 0, p.D), line("4", 0, p.D, 0, 0)};
  }
  if (p.turned) o = {o[2], o[3], o[0], o[1]};
  Solid n = raise(o, 0, p.H, kBase);
  if (p.notch) n = combine(n, raise(rect(50, -5, 70, 30), p.H - 12, 20, kNotch), Result::Cut, kNotch);
  st["corners"] = n;
  if (!p.noFillet) {
    std::vector<gp_Pnt> at{{0, 0, 5}, {p.W, 0, 5}, {0, p.D, 5}};
    if (!p.cutCorner) at.push_back({p.W, p.D, 5});
    n = fillet(n, through(n, TopAbs_EDGE, at), p.r, kRound);
  }
  st["top"] = n;
  n = shell(n, through(n, TopAbs_FACE, {{p.W / 2, p.D / 2 + 5, p.H}}), p.t, kShell);
  st["floor"] = n;
  const auto fan = [&] {
    n = combine(n, raise({circle("1", p.W * p.fanX, p.D / 2, p.fanR)}, -5, 5 + p.t + 1, kFan), Result::Cut, kFan);
  };
  if (p.fanFirst) fan();
  for (int i = 0; i < 4; ++i) {
    if (i == p.skipBoss) continue;
    const gp_Pnt c = bossAt(p, i, p.t);
    n = combine(n, raise({circle("1", c.X(), c.Y(), p.bossR)}, p.t, p.bossH, kBoss + i), Result::Add, kBoss + i);
    n = combine(n, raise({circle("1", c.X(), c.Y(), p.holeR)}, p.t + 2, p.bossH, kHole + i), Result::Cut, kHole + i);
  }
  if (!p.fanFirst) fan();
  st["late"] = n;
  return st;
}

struct Reference {
  std::string label, stage;
  TopAbs_ShapeEnum kind;
  std::function<std::vector<gp_Pnt>(const Params&)> at;  // where it is; empty: it's gone
};
using Points = std::vector<gp_Pnt>;

std::vector<Reference> references() {
  std::vector<Reference> r;
  const auto E = TopAbs_EDGE, F = TopAbs_FACE;
  const auto x = [](const Params& p, int i) { return i == 0 || i == 3 ? 0.0 : p.W; };
  const auto y = [](const Params& p, int i) { return i < 2 ? 0.0 : p.D; };
  for (int i = 0; i < 4; ++i) {
    const std::string n = std::to_string(i);
    r.push_back({"corner edge " + n, "corners", E, [=](const Params& p) -> Points {
                   if (p.cutCorner && i == 2) return {};
                   return {{x(p, i), y(p, i), 5}};
                 }});
    r.push_back({"bottom arc " + n, "late", E, [=](const Params& p) -> Points {
                   if (p.noFillet || (p.cutCorner && i == 2)) return {};
                   const double k = p.r * (1 - std::sqrt(0.5));
                   return {{x(p, i) > 0 ? p.W - k : k, y(p, i) > 0 ? p.D - k : k, 0}};
                 }});
    r.push_back({"bottom edge " + n, "late", E, [=](const Params& p) -> Points {
                   const Points mid{{p.W / 2, 0, 0}, {p.W, p.D / 2, 0}, {p.W / 2, p.D, 0}, {0, p.D / 2, 0}};
                   return {mid[i]};
                 }});
    r.push_back({"boss foot " + n, "late", E, [=](const Params& p) -> Points {
                   if (i == p.skipBoss) return {};
                   const gp_Pnt c = bossAt(p, i, p.t);
                   return {{c.X(), c.Y() + p.bossR, c.Z()}};
                 }});
  }
  r.push_back({"top face", "top", F, [](const Params& p) -> Points { return {{p.W / 2, p.D / 2 + 5, p.H}}; }});
  r.push_back({"inner floor", "floor", F, [](const Params& p) -> Points { return {{p.W / 2 + 1, p.D / 2, p.t}}; }});
  r.push_back({"boss 2 top", "late", F, [](const Params& p) -> Points {
                 if (p.skipBoss == 2) return {};
                 const gp_Pnt c = bossAt(p, 2, p.t + p.bossH);
                 return {{c.X() + (p.bossR + p.holeR) / 2, c.Y(), c.Z()}};
               }});
  r.push_back({"front face", "late", F, [](const Params& p) -> Points { return {{p.W / 4, 0, 10}}; }});
  r.push_back({"fan rim", "late", E, [](const Params& p) -> Points { return {{p.W * p.fanX, p.D / 2 + p.fanR, 0}}; }});
  r.push_back({"front rim edge", "late", E, [](const Params& p) -> Points {
                 if (p.notch) return {{p.W / 4, 0, p.H}, {p.W * 0.75, 0, p.H}};
                 return {{p.W / 2, 0, p.H}};
               }});
  return r;
}

}  // namespace

struct Edit {
  const char* first;
  void (*second)(Params&);
};
void PrintTo(const Edit& e, std::ostream* os) { *os << e.first; }
class Edits : public testing::TestWithParam<Edit> {};

TEST_P(Edits, KeepEveryReference) {
  static const auto base = build({});
  Params p;
  GetParam().second(p);
  const auto now = build(p);
  for (const auto& [stage, s] : now) {
    EXPECT_EQ(s.unnamed(), 0u) << stage;
    EXPECT_TRUE(sound(s.shape())) << stage;
  }
  for (const auto& r : references()) {
    const auto was = through(base.at(r.stage), r.kind, r.at({}));
    ASSERT_EQ(was.size(), 1u) << r.label;
    const doc::ShapeRef ref = base.at(r.stage).refer(was[0], 100);
    EXPECT_TRUE(ref.around.empty()) << r.label << " isn't unique: " << ref.name;
    const auto points = r.at(p);
    const auto truth = through(now.at(r.stage), r.kind, points);
    EXPECT_EQ(truth.empty(), points.empty()) << r.label << " isn't where it should be";
    const auto found = now.at(r.stage).find(ref);
    EXPECT_FALSE(found.unsure) << r.label;
    EXPECT_TRUE(sameSet(found.shapes, truth))
        << r.label << " = " << ref.name << ": found " << found.shapes.size();
  }
}

INSTANTIATE_TEST_SUITE_P(
    Part, Edits,
    testing::Values(Edit{"Nothing", [](Params&) {}}, Edit{"Wider", [](Params& p) { p.W = 160; }},
                    Edit{"AllSizes", [](Params& p) { p.W = 200, p.D = 60, p.H = 25, p.fanR = 12; }},
                    Edit{"ThickerWall", [](Params& p) { p.t = 3.5; }},
                    Edit{"WallThickerThanTheCorners", [](Params& p) { p.t = 8, p.inset = 16; }},
                    Edit{"RounderCorners", [](Params& p) { p.r = 10; }},
                    Edit{"NotchBeforeTheRounding", [](Params& p) { p.notch = true; }},
                    Edit{"CornerCutOff", [](Params& p) { p.cutCorner = true, p.inset = 14, p.skipBoss = 2; }},
                    Edit{"BossDeleted", [](Params& p) { p.skipBoss = 1; }},
                    Edit{"FanMoved", [](Params& p) { p.fanX = 0.35, p.fanR = 10; }},
                    Edit{"FanBeforeTheBosses", [](Params& p) { p.fanFirst = true; }},
                    Edit{"SketchInAnotherOrder", [](Params& p) { p.turned = true; }},
                    Edit{"NoRounding", [](Params& p) { p.noFillet = true; }}),
    [](const auto& info) { return info.param.first; });

// Pieces of one face have one name. A reference to one of them finds it by what is around it or
// by its shape, or says that it isn't sure.
namespace {
struct Slotted {
  double W = 120, D = 60, H = 30, x = 40, w = 20, d = 10;
  bool second = false;
};
Solid slotted(const Slotted& p) {
  Solid n = raise(rect(0, 0, p.W, p.D), 0, p.H, 1);
  if (p.second) n = combine(n, raise(rect(90, -5, 100, p.D + 5), p.H - 5, 20, 3), Result::Cut, 3);
  return combine(n, raise(rect(p.x, -5, p.x + p.w, p.D + 5), p.H - p.d, 20, 2), Result::Cut, 2);
}
}  // namespace

TEST(Pieces, OneOfThemIsFoundOrFlagged) {
  const Solid base = slotted({});
  const auto left = [](const Slotted& p) { return gp_Pnt(p.x / 2, p.D / 2, p.H); };
  const auto right = [](const Slotted& p) { return gp_Pnt((p.x + p.w + p.W) / 2, p.D / 2, p.H); };
  const auto l = base.refer(through(base, TopAbs_FACE, {left({})}).at(0), 9);
  const auto r = base.refer(through(base, TopAbs_FACE, {right({})}).at(0), 9);
  EXPECT_EQ(l.name, "1/end");
  EXPECT_EQ(r.name, l.name);
  EXPECT_NE(l.around, r.around);
  EXPECT_EQ(l.hint.size(), doc::kShapeHintSize);
  for (const Slotted& p : {Slotted{}, Slotted{.W = 200}, Slotted{.x = 75}, Slotted{.w = 45, .d = 20},
                           Slotted{.W = 70, .D = 25, .H = 15, .x = 40, .w = 8, .d = 5}}) {
    const Solid s = slotted(p);
    EXPECT_TRUE(sameSet(s.find(l).shapes, through(s, TopAbs_FACE, {left(p)}))) << p.W << " " << p.x;
    EXPECT_TRUE(sameSet(s.find(r).shapes, through(s, TopAbs_FACE, {right(p)}))) << p.W << " " << p.x;
  }
  // The right one was cut in two: which one is meant isn't clear, and it never becomes the left.
  const Solid s = slotted({.second = true});
  EXPECT_EQ(s.find(l).shapes.size(), 1u);
  EXPECT_TRUE(s.find(r).unsure);
  // Made to the whole face, a reference means all of its pieces.
  const Solid whole = raise(rect(0, 0, 120, 60), 0, 30, 1);
  const auto top = whole.refer(through(whole, TopAbs_FACE, {{10, 10, 30}}).at(0), 9);
  EXPECT_EQ(s.find(top).shapes.size(), 3u);
  EXPECT_FALSE(s.find(top).unsure);
}

// The two rims of a narrow groove lie between the same two faces, close together.
TEST(Pieces, CloseOnesAreFoundWhereNothingChanged) {
  const auto grooved = [](double at) {
    const Solid block = raise(rect(0, 0, 120, 80), 0, 50, 1);
    return combine(block, raise({circle("1", at, 40, 20)}, 45, 10, 2), Result::Cut, 2);
  };
  const auto ringed = [&](double at) {
    return combine(grooved(at), raise({circle("1", at, 40, 19)}, 40, 10, 2), Result::Add, 2);
  };
  const Solid a = ringed(60);
  for (int i = 1; i <= a.edges().Extent(); ++i) {
    const auto ref = a.refer(a.edges()(i), 7);
    const auto found = a.find(ref);
    ASSERT_EQ(found.shapes.size(), 1u) << ref.name;
    EXPECT_FALSE(found.unsure);
    EXPECT_TRUE(found.shapes[0].IsSame(a.edges()(i))) << ref.name;
  }
}

TEST(Names, LongOnesAreShortened) {
  EXPECT_EQ(shorten("7/12", 10), "7/12");
  const std::string a = shorten("7<" + std::string(500, 'a') + ">", 400), b = shorten("7<" + std::string(501, 'a') + ">", 400);
  EXPECT_EQ(a.substr(0, 2), "7#");
  EXPECT_LE(a.size(), 40u);
  EXPECT_NE(a, b);
  // Rounding roundings again and again keeps names in bounds and references working.
  Solid s = raise(rect(0, 0, 50, 50), 0, 50, 1);
  for (EntityId step = 2; step < 9; ++step) {
    const auto e = through(s, TopAbs_EDGE, {{25, 0, 50}, {25, 50.0, 50}});
    if (e.empty()) break;
    s = chamfer(s, {e[0]}, 1.0 / double(step), step);
  }
  for (int i = 1; i <= s.edges().Extent(); ++i) {
    const auto r = s.refer(s.edges()(i), 1);
    EXPECT_LE(r.name.size(), doc::kMaxShapeName);
    EXPECT_FALSE(s.find(r).shapes.empty()) << r.name;
  }
}
