// SPDX-License-Identifier: GPL-3.0-or-later
// Copying parts from another document with all they are made with.
#include <gtest/gtest.h>

#include "document/box.h"
#include "document/shapes.h"
#include "enclosure.h"
#include "expr/expr.h"
#include "part/insert.h"
#include "part/measure.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {

PartPtr build(const doc::Document& d) { return Builder([&](const std::string& id) { return d.file(id); }).build(d.snapshot()); }

void expectBuilt(const PartState& p) {
  for (const auto& s : p.steps) EXPECT_EQ(s.message, "") << s.type << " #" << s.id;
}

}  // namespace

TEST(Insert, NamesOfTheCopy) {
  const auto to = [](EntityId id) { return id + 98; };
  EXPECT_EQ(doc::renamed("face", "7/12", to), "105/110");
  EXPECT_EQ(doc::renamed("face", "7/12:s2", to), "105/110:s2");
  EXPECT_EQ(doc::renamed("face", "7/12@13", to), "105/110@111");
  EXPECT_EQ(doc::renamed("face", "7/12@n3", to), "105/110@n3");
  EXPECT_EQ(doc::renamed("face", "9/f3", to), "107/f3");
  EXPECT_EQ(doc::renamed("face", "20<7/12*3.2>", to), "118<105/110*3.2>");
  EXPECT_EQ(doc::renamed("face", "9<7/start&8/end>", to), "107<105/start&106/end>");
  EXPECT_EQ(doc::renamed("edge", "1/2&3/end", to), "101/end&99/100");  // sorted again
  EXPECT_EQ(doc::renamed("area", "1+ 2:s3-", to), "100:s3- 99+");
  EXPECT_EQ(doc::renamed("face", "7#0123456789abcdef0123456789abcdef", to), "105#0123456789abcdef0123456789abcdef");
  EXPECT_EQ(doc::renamed("face", "", to), "");
  EXPECT_EQ(doc::renamed("face", "7<8", to), "105<8");
  EXPECT_EQ(expr::renameVariables("2*wall + wall_t/1e5 - sqrt(wall) mm",
                                  [](std::string_view n) { return n == "wall" ? std::optional<std::string>("w") : std::nullopt; }),
            "2*w + wall_t/1e5 - sqrt(w) mm");
}

TEST(Insert, TheEnclosureTwice) {
  Enclosure e;
  const PartsPtr parts = readParts(e.d);
  EXPECT_NE(toJson(*parts).find("\"size\":[120"), std::string::npos) << toJson(*parts);
  EXPECT_EQ(parts->bodies, std::vector<EntityId>{e.body});
  const double volume = volumeOf(*parts->state->bodies.at(e.body));

  doc::Document d;
  doc::addBox(d, {300, 0, 0, 10, 10, 10}, "There");
  d.begin("wall");
  d.set(d.create("variable", "wall"), "expression", std::string("5 mm"));  // another one
  d.commit();
  const EntityId a = insertParts(d, *parts, {e.body}).at(0);
  const EntityId b = insertParts(d, *parts, {e.body}).at(0);
  EXPECT_NE(a, b);
  PartPtr p = build(d);
  expectBuilt(*p);
  ASSERT_EQ(p->bodies.size(), 3u);
  EXPECT_NEAR(volumeOf(*p->bodies.at(a)), volume, 1e-6 * volume);
  EXPECT_NEAR(volumeOf(*p->bodies.at(b)), volume, 1e-6 * volume);
  // Its faces have the names that the references were given.
  const Solid &from = *parts->state->bodies.at(e.body), &copy = *p->bodies.at(a);
  ASSERT_EQ(from.faces().Extent(), copy.faces().Extent());

  // Its own wall thickness, which isn't the one that was there.
  EntityId wall = 0;
  for (const EntityId id : d.list("variable")) {
    if (d.get(id)->name == "wall_2") wall = id;
  }
  ASSERT_NE(wall, 0u);
  EXPECT_EQ(d.list("variable").size(), 2u);  // the second copy goes by the first's
  d.begin("wall");
  d.set(wall, "expression", std::string("4 mm"));
  d.commit();
  p = build(d);
  expectBuilt(*p);
  EXPECT_GT(volumeOf(*p->bodies.at(a)), 1.3 * volume);
  d.undo();

  // One edit each.
  d.undo(), d.undo();
  EXPECT_EQ(d.list("body").size(), 1u);
  EXPECT_THROW(insertParts(d, *parts, {e.wall}), Error);
}

TEST(Insert, OtherUnitsTakeTheSizesOnly) {
  Enclosure e;
  const PartsPtr parts = readParts(e.d);
  doc::Document d;
  d.begin("units");
  d.set(doc::kDocumentEntity, "units", std::string("in"));
  d.commit();
  const EntityId a = insertParts(d, *parts, {e.body}).at(0);
  EXPECT_TRUE(d.list("variable").empty());
  const PartPtr p = build(d);
  expectBuilt(*p);
  EXPECT_NEAR(volumeOf(*p->bodies.at(a)), volumeOf(*parts->state->bodies.at(e.body)), 1);
}
