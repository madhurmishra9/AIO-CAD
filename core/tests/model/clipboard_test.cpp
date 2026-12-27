// SPDX-License-Identifier: GPL-3.0-or-later
// Copy and paste (ADR-028): what comes along, how names meet, and what stays behind.
#include "plan/clipboard.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>

#include "document/attachments.h"
#include "document/edit.h"
#include "error.h"
#include "media/picture.h"
#include "plan/link.h"
#include "rules.h"

using namespace aiocad;
using namespace aiocad::testing;
using plan::copyObjects;
using plan::paste;

namespace {

EntityId refOf(const Document& d, EntityId id, const char* prop) { return std::get<Ref>(d.get(id)->props.at(prop)).id; }
double num(const Document& d, EntityId id, const char* prop) { return std::get<double>(d.get(id)->props.at(prop)); }
std::string name(const Document& d, EntityId id) { return d.get(id)->name; }

template <class F>
EntityId make(Document& d, const char* type, F&& f, const std::string& name = {}) {
  d.begin("make");
  const EntityId id = d.create(type, name);
  f(id);
  d.commit();
  return id;
}

// A block with a circle of this radius on a layer.
EntityId block(Document& d, const std::string& name, double radius, const std::string& layer = "0") {
  d.begin("block");
  EntityId on = 0;
  for (EntityId l : d.list("layer")) on = d.get(l)->name == layer ? l : on;
  if (!on) on = d.create("layer", layer);
  const EntityId b = d.create("block", name), c = d.create("circle");
  d.set(c, "owner", Ref{b});
  d.set(c, "radius", radius);
  d.set(c, "layer", Ref{on});
  d.commit();
  return b;
}
EntityId insert(Document& d, EntityId b) {
  return make(d, "insert", [&](EntityId id) { d.set(id, "block", Ref{b}); });
}

}  // namespace

TEST(Clipboard, WithinADocument) {
  Box b;
  const EntityId g = make(b.d, "group", [&](EntityId id) { b.d.set(id, "members", Refs{b.bottom, b.right, b.top, b.left}); });
  const auto before = b.d.snapshot();
  auto c = copyObjects(b.d, {b.bottom, b.right, b.top, b.left, b.width, b.height});
  EXPECT_EQ(b.d.snapshot(), before);
  EXPECT_EQ(c.left, 0u);
  EXPECT_EQ(c.objects.size(), 6u);
  EXPECT_FALSE(c.clip->canUndo());
  EXPECT_FALSE(c.clip->dirty());
  // The clip keeps what was copied, whatever happens to the original.
  b.set(b.width, "length", 60.0);
  const auto p = paste(b.d, *c.clip, kNoEntity, {500, 0});
  EXPECT_EQ(b.d.undoLabel(), "Paste");
  ASSERT_EQ(p.objects.size(), 6u);
  const Vec2 end = b.at(p.objects[0], "end");
  EXPECT_NEAR(end.x, 620, 1e-9);
  EXPECT_EQ(b.d.list("group").size(), 2u);
  EXPECT_EQ(b.d.list("constraint").size(), 18u);
  b.check();
  b.set(p.objects[4], "length", 200.0);  // it drives the copy
  EXPECT_NEAR(b.at(p.objects[1], "start").x, 700, 1e-7);
  EXPECT_NEAR(b.at(b.right, "start").x, 60, 1e-7);
  // Again, from the same clip; and one step takes it back.
  paste(b.d, *c.clip, kNoEntity, {0, 500});
  EXPECT_EQ(b.d.list("line").size(), 12u);
  b.d.undo();
  EXPECT_EQ(b.d.list("line").size(), 8u);
  EXPECT_TRUE(b.d.get(g));
  EXPECT_THROW(copyObjects(b.d, {}), Error);
  EXPECT_THROW(copyObjects(b.d, {g, 99999}), Error);
}

TEST(Clipboard, PartOfWhatIsConstrained) {
  Box b;
  const auto c = copyObjects(b.d, {b.bottom, b.right, b.width, b.height});
  Drawing to;
  const auto p = paste(to.d, *c.clip, kNoEntity, {0, 0});
  EXPECT_EQ(to.d.list("line").size(), 2u);
  EXPECT_EQ(to.d.list("dimension").size(), 2u);
  to.check();
  // A dimension without what it is on measures what it did, and drives nothing.
  const auto alone = copyObjects(b.d, {b.width});
  const auto q = paste(to.d, *alone.clip, kNoEntity, {0, 0});
  EXPECT_FALSE(std::get<bool>(to.d.get(q.objects[0])->props.at("driving")));
  EXPECT_TRUE(std::get<Anchors>(to.d.get(q.objects[0])->props.at("anchors")).empty());
}

TEST(Clipboard, LayersGoByName) {
  Document from, to;
  from.begin("layers");
  const EntityId red = from.create("layer", "Walls"), blue = from.create("layer", "Pipes");
  from.set(red, "colour", Colour{0xFF0000FF});
  from.set(blue, "colour", Colour{0x0000FFFF});
  const EntityId a = from.create("line"), b = from.create("line"), c = from.create("line");
  from.set(a, "layer", Ref{red});
  from.set(b, "layer", Ref{blue});
  from.commit();
  to.begin("layers");
  const EntityId own = to.create("layer", "WALLS");
  to.set(own, "colour", Colour{0x00FF00FF});
  to.commit();
  const auto p = paste(to, *copyObjects(from, {a, b, c}).clip, kNoEntity, {0, 0});
  EXPECT_EQ(refOf(to, p.objects[0], "layer"), own);
  EXPECT_EQ(std::get<Colour>(to.get(own)->props.at("colour")).rgba, 0x00FF00FFu);
  const EntityId pipes = refOf(to, p.objects[1], "layer");
  EXPECT_EQ(name(to, pipes), "Pipes");
  EXPECT_EQ(std::get<Colour>(to.get(pipes)->props.at("colour")).rgba, 0x0000FFFFu);
  EXPECT_EQ(name(to, refOf(to, p.objects[2], "layer")), "0");
  EXPECT_EQ(to.list("layer").size(), 3u);
}

TEST(Clipboard, BlocksAndStylesByWhatTheyAre) {
  Document from, to;
  const EntityId bolt = block(from, "Bolt", 5, "Steel"), plate = block(from, "Plate", 50);
  from.begin("nest");
  const EntityId in = from.create("insert");
  from.set(in, "block", Ref{bolt});
  from.set(in, "owner", Ref{plate});
  const EntityId style = from.create("dim_style", "Fine");
  from.commit();
  const EntityId i = insert(from, plate);
  const EntityId dim = make(from, "dimension", [&](EntityId id) { from.set(id, "style", Ref{style}); });
  const auto c = copyObjects(from, {i, dim});
  EXPECT_EQ(c.clip->list("block").size(), 2u);

  auto p = paste(to, *c.clip, kNoEntity, {0, 0});
  EXPECT_EQ(to.list("block").size(), 2u);
  EXPECT_EQ(name(to, refOf(to, p.objects[0], "block")), "Plate");
  EXPECT_EQ(name(to, refOf(to, p.objects[1], "style")), "Fine");
  // The same ones again, and into the drawing it came from: nothing new.
  paste(to, *c.clip, kNoEntity, {0, 0});
  paste(from, *c.clip, kNoEntity, {0, 0});
  for (const Document* d : {&from, &to}) {
    EXPECT_EQ(d->list("block").size(), 2u);
    EXPECT_EQ(d->list("dim_style").size(), 1u);
    EXPECT_EQ(d->list("layer").size(), 2u);
  }
  // Another bolt of that name: a new one, and so the plate that has it. Both are found the next time.
  Document third;
  const EntityId other = block(third, "BOLT", 6);
  third.begin("style");
  third.set(third.create("dim_style", "Fine"), "dim_text_height", 9.0);
  third.commit();
  for (int k = 0; k < 2; ++k) {
    p = paste(third, *c.clip, kNoEntity, {0, 0});
    std::set<std::string> names;
    for (EntityId b : third.list("block")) names.insert(name(third, b));
    EXPECT_EQ(names, (std::set<std::string>{"BOLT", "Bolt 2", "Plate"}));
    EXPECT_EQ(name(third, refOf(third, p.objects[1], "style")), "Fine 2");
    EXPECT_EQ(third.list("dim_style").size(), 2u);
  }
  EXPECT_EQ(num(third, third.listIn("circle", other).at(0), "radius"), 6);
}

TEST(Clipboard, SizesComputedFromVariables) {
  const auto with = [](Document& d, const char* text, const char* units = "mm") {
    d.begin("v");
    d.set(kDocumentEntity, "units", std::string(units));
    d.set(d.create("variable", "w"), "expression", std::string(text));
    d.commit();
  };
  Document from;
  with(from, "20 mm");
  from.begin("draw");
  const EntityId a = from.create("circle"), b = from.create("circle"), h = from.create("variable", "h");
  from.set(h, "expression", std::string("w * 2"));
  from.setExpression(a, "radius", "w / 2");
  from.setExpression(b, "radius", "h + 1");
  from.commit();
  const auto c = copyObjects(from, {a, b});
  const auto computed = [&](Document& to) {
    const auto p = paste(to, *c.clip, kNoEntity, {0, 0});
    EXPECT_DOUBLE_EQ(num(to, p.objects[0], "radius"), 10);
    EXPECT_DOUBLE_EQ(num(to, p.objects[1], "radius"), 41);
    return std::pair(!to.get(p.objects[0])->exprs.empty(), !to.get(p.objects[1])->exprs.empty());
  };
  EXPECT_EQ(computed(from), std::pair(true, true));
  Document none, same, other, inches;
  with(same, "10 mm + 10 mm");
  with(other, "30 mm");
  with(inches, "20 mm", "in");
  EXPECT_EQ(computed(none), std::pair(false, false));
  EXPECT_EQ(computed(same), std::pair(true, false));  // there is no h
  EXPECT_EQ(computed(other), std::pair(false, false));
  EXPECT_EQ(computed(inches), std::pair(false, false));
  EXPECT_EQ(none.list("variable").size(), 0u);
}

TEST(Clipboard, PlansAndPlaces) {
  Document from, to;
  from.begin("plan");
  const EntityId w = from.create("wall"), w2 = from.create("wall"), door = from.create("opening"), window = from.create("opening"),
                 room = from.create("room", "Kitchen"), l = from.create("line"), t = from.create("text");
  from.set(door, "wall", Ref{w});
  from.set(window, "wall", Ref{w2});
  from.commit();
  const auto c = copyObjects(from, {window, w, room, l, t});  // the window without its wall
  EXPECT_EQ(c.left, 1u);
  EXPECT_EQ(c.objects, (std::vector<EntityId>{w, room, l, t}));
  EXPECT_EQ(c.clip->list("opening").size(), 1u);

  to.begin("places");
  const EntityId floor = to.create("level", "First"), sheet = to.create("sheet"), sketch = to.create("sketch");
  to.commit();
  auto p = paste(to, *c.clip, floor, {1000, 0});
  EXPECT_EQ(p.left, 0u);
  EXPECT_EQ(p.objects.size(), 5u);
  EXPECT_EQ(to.listIn("wall", floor).size(), 1u);
  const EntityId copied = to.listIn("opening", floor).at(0);
  EXPECT_EQ(refOf(to, copied, "wall"), to.listIn("wall", floor).at(0));
  EXPECT_EQ(std::get<Point>(to.get(to.list("wall")[0])->props.at("start")).x, 1000);
  EXPECT_EQ(name(to, to.list("room").at(0)), "Kitchen");
  p = paste(to, *c.clip, sheet, {0, 0});
  EXPECT_EQ(p.left, 3u);  // wall, door and room
  EXPECT_EQ(p.objects.size(), 2u);
  p = paste(to, *c.clip, sketch, {0, 0});
  EXPECT_EQ(p.left, 4u);
  EXPECT_EQ(to.listIn("line", sketch).size(), 1u);
  EXPECT_THROW(paste(to, *copyObjects(from, {room}).clip, sketch, {0, 0}), Error);
  EXPECT_THROW(paste(to, *c.clip, 99999, {0, 0}), Error);
  EXPECT_FALSE(to.inTransaction());

  // Paper has no constraints; a table is for paper.
  Box b;
  p = paste(to, *copyObjects(b.d, {b.bottom, b.right, b.width}).clip, sheet, {0, 0});
  EXPECT_EQ(to.list("constraint").size(), 0u);
  EXPECT_FALSE(std::get<bool>(to.get(p.objects[2])->props.at("driving")));
  EXPECT_EQ(std::get<Anchors>(to.get(p.objects[2])->props.at("anchors")).at(0).id, p.objects[0]);
  const EntityId table = make(to, "table", [&](EntityId id) { to.set(id, "owner", Ref{sheet}); });
  const auto cells = copyObjects(to, {table});
  EXPECT_THROW(paste(to, *cells.clip, kNoEntity, {0, 0}), Error);
  EXPECT_EQ(paste(to, *cells.clip, sheet, {0, 0}).objects.size(), 1u);
}

TEST(Clipboard, HatchesFollowTheirBoundary) {
  Drawing d;
  const EntityId a = d.circle({0, 0}, 20);
  d.d.begin("hatch");
  edit::hatchObjects(d.d, {a}, 0.1, {});
  d.d.commit();
  const EntityId hatch = d.d.list("hatch").at(0);
  Drawing to;
  auto p = paste(to.d, *copyObjects(d.d, {a, hatch}).clip, kNoEntity, {100, 0});
  EXPECT_EQ(std::get<Anchors>(to.d.get(p.objects[1])->props.at("anchors")).at(0).id, p.objects[0]);
  p = paste(to.d, *copyObjects(d.d, {hatch}).clip, kNoEntity, {0, 0});
  EXPECT_TRUE(std::get<Anchors>(to.d.get(p.objects[0])->props.at("anchors")).empty());
}

TEST(Clipboard, LinksAndPictures) {
  Document other, from, to;
  const EntityId inner = block(other, "Bolt", 5);
  insert(other, inner);
  from.begin("link");
  const EntityId link = plan::link(from, 0, "Steelwork", "/jobs/steel.aiocad", "one", other);
  from.commit();
  const EntityId i = insert(from, link);
  std::ifstream file(std::string(AIOCAD_FIXTURES_DIR) + "/pictures/corners.png", std::ios::binary);
  const auto picture = media::readPicture({std::istreambuf_iterator<char>(file), {}});
  const std::string media = from.addPicture(picture);
  const EntityId image = make(from, "image", [&](EntityId id) { from.set(id, "media", media); });
  block(to, "First", 1);  // so that ids differ
  const auto c = copyObjects(from, {i, image});
  paste(to, *c.clip, kNoEntity, {0, 0});
  EXPECT_TRUE(to.picture(media));
  EntityId there = 0;
  for (EntityId b : to.list("block")) there = name(to, b) == "Steelwork" ? b : there;
  ASSERT_NE(there, 0u);
  EXPECT_EQ(std::get<std::string>(to.get(there)->props.at("source")), "link:/jobs/steel.aiocad");
  size_t within = 0;
  for (EntityId b : to.list("block")) within += std::get<std::string>(to.get(b)->props.at("source")) == plan::partOfLink(there);
  EXPECT_EQ(within, 1u);
  const size_t blocks = to.list("block").size();
  paste(to, *c.clip, kNoEntity, {0, 0});
  EXPECT_EQ(to.list("block").size(), blocks);
}

TEST(Clipboard, FontsComeAlong) {
  Document from, to;
  std::ifstream f(std::string(AIOCAD_FIXTURES_DIR "/../../third_party/fonts/noto/NotoSans-Regular.ttf"), std::ios::binary);
  const auto file = media::keepFile({std::istreambuf_iterator<char>(f), {}});
  const std::string media = from.addFile(file);
  make(from, "font", [&](EntityId id) { from.set(id, "media", media); }, "Workshop");
  const EntityId plain = make(from, "text", [](EntityId) {});
  const EntityId t = make(from, "text", [&](EntityId id) { from.set(id, "font", media); });
  paste(to, *copyObjects(from, {plain}).clip, kNoEntity, {0, 0});
  EXPECT_TRUE(to.list("font").empty());
  const auto c = copyObjects(from, {t});
  paste(to, *c.clip, kNoEntity, {0, 0});
  paste(to, *c.clip, kNoEntity, {0, 0});
  ASSERT_EQ(to.list("font").size(), 1u);
  EXPECT_EQ(name(to, to.list("font")[0]), "Workshop");
  EXPECT_TRUE(to.file(media));
}

TEST(EditBenchmark, TenThousandObjectsInADrawingOfFiftyThousand) {
  Document d;
  d.begin("draw");
  std::vector<EntityId> ids;
  for (int i = 0; i < 50000; ++i) {
    const double x = i % 250 * 20, y = i / 250 * 20;
    const EntityId id = d.create(i % 5 ? "line" : "circle");
    if (i % 5) {
      d.set(id, "start", Point{x, y});
      d.set(id, "end", Point{x + (i % 2 ? 20 : 0), y + (i % 2 ? 0 : 20)});
    } else {
      d.set(id, "centre", Point{x, y});
    }
    if (i < 10000) ids.push_back(id);
  }
  d.commit();
  const auto ms = [](auto&& f) {
    const auto t0 = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  };
  plan::Copied c;
  plan::Pasted p;
  const double copy = ms([&] { c = copyObjects(d, ids); });
  const double put = ms([&] { p = paste(d, *c.clip, kNoEntity, {0, 9000}); });
  EXPECT_EQ(p.objects.size(), 10000u);
  std::vector<geom2d::Affine> maps;
  for (int i = 1; i <= 100; ++i) maps.push_back(geom2d::Affine::translate({0, i * 10000.0}));
  std::vector<EntityId> made;
  const double array = ms([&] { made = edit::array(d, {ids.begin(), ids.begin() + 100}, maps); });
  EXPECT_EQ(made.size(), 10000u);
  const double match = ms([&] {
    d.begin("m");
    d.set(ids[0], "lineweight", int64_t{50});
    d.commit();
    edit::match(d, ids[0], ids);
  });
  std::vector<EntityId> lines;
  for (EntityId id : ids) {
    if (d.get(id)->type == "line") lines.push_back(id);
  }
  edit::Joined j;
  const double join = ms([&] { j = edit::join(d, lines); });
  EXPECT_LT(j.objects.size(), lines.size());
  std::printf("[ benchmark ] 10000 objects in 50000: copy %.1f ms, paste %.1f ms, array %.1f ms, match %.1f ms, join %.1f ms\n",
              copy, put, array, match, join);
}
