// SPDX-License-Identifier: GPL-3.0-or-later
// Linked drawings (M6b): another file as one block, read again, exported, made part of this one.
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "document/document.h"
#include "document/edit.h"
#include "draw2d/drawing.h"
#include "error.h"
#include "io/aiocad_file.h"
#include "media/picture.h"
#include "plan/link.h"

using namespace aiocad;
using doc::Entity;
using doc::EntityId;
using doc::Point;
using doc::Ref;

namespace {

// Another file: a line on its own layer, a wall, a dimension, a block in a block, a picture, a sheet.
struct Other {
  doc::Document d;
  EntityId line = 0, layer = 0;
  Other() {
    d.begin("other");
    layer = d.create("layer", "Steel");
    d.set(layer, "colour", doc::Colour{0xFF0000FF});
    line = d.create("line");
    d.set(line, "end", Point{1000, 0});
    d.set(line, "layer", Ref{layer});
    const EntityId wall = d.create("wall");
    d.set(wall, "start", Point{0, 5000});
    d.set(wall, "end", Point{4000, 5000});
    const EntityId dim = d.create("dimension");
    d.set(dim, "points", doc::Points{{0, 0, 0}, {1000, 0, 0}, {500, 300, 0}});
    d.set(doc::kDocumentEntity, "dim_text_height", 120.0);
    const EntityId inner = d.create("block", "Bolt"), outer = d.create("block", "Plate");
    const EntityId circle = d.create("circle");
    d.set(circle, "owner", Ref{inner});
    const EntityId bolt = d.create("insert");
    d.set(bolt, "block", Ref{inner});
    d.set(bolt, "owner", Ref{outer});
    const EntityId plate = d.create("insert");
    d.set(plate, "block", Ref{outer});
    d.set(plate, "position", Point{2000, 0});
    d.create("sheet");
    d.commit();
  }
};

std::vector<Entity> in(const doc::Document& d, EntityId owner, std::string_view type) {
  std::vector<Entity> out;
  for (EntityId id : d.listIn(type, owner)) out.push_back(*d.get(id));
  return out;
}

EntityId linkIn(doc::Document& d, const doc::Document& from, EntityId block = 0, const char* stamp = "one") {
  d.begin("link");
  const EntityId id = plan::link(d, block, "Steelwork", "/jobs/steelwork.aiocad", stamp, from);
  d.commit();
  return id;
}

}  // namespace

TEST(Link, ShowsWhatTheOtherFileDraws) {
  const Other other;
  doc::Document d;
  const EntityId block = linkIn(d, other.d);
  const Entity b = *d.get(block);
  EXPECT_EQ(b.name, "Steelwork");
  EXPECT_EQ(std::get<std::string>(b.props.at("source")), "link:/jobs/steelwork.aiocad");
  EXPECT_EQ(std::get<std::string>(b.props.at("stamp")), "one");
  // The line and its layer.
  std::set<std::string> layers;
  bool found = false;
  for (const Entity& l : in(d, block, "line")) {
    const Entity layer = *d.get(std::get<Ref>(l.props.at("layer")).id);
    layers.insert(layer.name);
    if (layer.name != "Steelwork - Steel") continue;
    found = true;
    EXPECT_EQ(std::get<Point>(l.props.at("end")), (Point{1000, 0}));
    EXPECT_EQ(std::get<doc::Colour>(layer.props.at("colour")).rgba, 0xFF0000FFu);
  }
  EXPECT_TRUE(found);
  EXPECT_TRUE(layers.count("Steelwork - A-WALL"));
  // The dimension as it looks there: its text is 120 high, whatever this drawing's style is.
  EXPECT_TRUE(in(d, block, "dimension").empty());
  const auto texts = in(d, block, "text");
  EXPECT_TRUE(std::any_of(texts.begin(), texts.end(), [](const Entity& t) {
    return std::get<std::string>(t.props.at("text")) == "1000" && std::get<double>(t.props.at("height")) == 120;
  }));
  // The block in a block; and no sheets.
  const auto plates = in(d, block, "insert");
  ASSERT_EQ(plates.size(), 1u);
  const EntityId plate = std::get<Ref>(plates[0].props.at("block")).id;
  EXPECT_EQ(d.get(plate)->name, "Steelwork - Plate");
  const auto bolts = in(d, plate, "insert");
  ASSERT_EQ(bolts.size(), 1u);
  EXPECT_EQ(in(d, std::get<Ref>(bolts[0].props.at("block")).id, "circle").size(), 1u);
  EXPECT_TRUE(d.list("sheet").empty());
  EXPECT_TRUE(d.listIn("line", 0).empty()) << "nothing outside the block";
  // It survives a file.
  const auto file = io::serialize(d.snapshotForSave());
  const auto again = io::deserialize(file.data(), file.size());
  EXPECT_EQ(again->snapshot(), d.snapshot());
}

TEST(Link, ReadAgainInPlace) {
  Other other;
  doc::Document d;
  const EntityId block = linkIn(d, other.d);
  d.begin("place");
  const EntityId insert = d.create("insert");
  d.set(insert, "block", Ref{block});
  d.set(*d.list("layer").rbegin(), "visible", false);
  d.commit();
  const size_t layers = d.list("layer").size(), blocks = d.list("block").size(), all = d.size();
  // Nothing changed there: nothing does here.
  EXPECT_EQ(linkIn(d, other.d, block), block);
  EXPECT_EQ(d.list("layer").size(), layers);
  EXPECT_EQ(d.list("block").size(), blocks);
  EXPECT_EQ(d.size(), all);
  EXPECT_FALSE(std::get<bool>(d.get(*d.list("layer").rbegin())->props.at("visible"))) << "layers stay as they are shown here";
  // Longer there: longer here, in the insert that was there, and undone in one step.
  other.d.begin("longer");
  other.d.set(other.line, "end", Point{9000, 0});
  other.d.commit();
  linkIn(d, other.d, block, "two");
  draw2d::Scene scene;
  for (const Entity& e : d.snapshot()) scene.put(e);
  EXPECT_NEAR(draw2d::draw(scene, *d.get(insert), {}).bounds.max.x, 9000, 1);
  EXPECT_EQ(std::get<std::string>(d.get(block)->props.at("stamp")), "two");
  d.undo();
  EXPECT_EQ(std::get<std::string>(d.get(block)->props.at("stamp")), "one");
  // A second link of that name is another block with its own layers.
  const EntityId second = linkIn(d, other.d);
  EXPECT_NE(second, block);
  EXPECT_EQ(d.get(second)->name, "Steelwork 2");
}

TEST(Link, IsntEditedUntilItIsOurs) {
  const Other other;
  doc::Document d;
  const EntityId block = linkIn(d, other.d);
  d.begin("place");
  const EntityId insert = d.create("insert");
  d.set(insert, "block", Ref{block});
  d.commit();
  EXPECT_THROW(doc::edit::explode(d, {insert}, "explode"), Error);
  d.begin("ours");
  plan::unlink(d, block);
  d.commit();
  for (EntityId id : d.list("block")) EXPECT_EQ(std::get<std::string>(d.get(id)->props.at("source")), "");
  EXPECT_GT(doc::edit::explode(d, {insert}, "explode").size(), 4u);
  d.begin("no");
  EXPECT_THROW(plan::unlink(d, block), Error);
  EXPECT_THROW(plan::link(d, block, "", "x", "", other.d), Error);
  EXPECT_THROW(plan::link(d, 0, "x", "x", "", doc::Document()), Error) << "nothing is drawn there";
  d.abort();
}

TEST(Link, Pictures) {
  std::ifstream f(std::string(AIOCAD_FIXTURES_DIR) + "/pictures/corners.png", std::ios::binary);
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), {});
  doc::Document other, d;
  const std::string id = other.addPicture(media::readPicture(bytes));
  other.begin("picture");
  other.set(other.create("image"), "media", id);
  other.commit();
  const EntityId block = linkIn(d, other);
  ASSERT_EQ(in(d, block, "image").size(), 1u);
  ASSERT_TRUE(d.picture(id));
  EXPECT_EQ(d.picture(id)->width, 48);
}
