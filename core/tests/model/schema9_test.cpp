// SPDX-License-Identifier: GPL-3.0-or-later
// Schema 9 (ADR-025): groups, dimension styles and fonts, as data, and the file format.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "document/document.h"
#include "draw2d/dimension.h"
#include "error.h"
#include "io/aiocad_file.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

using Given = std::vector<std::pair<const char*, Value>>;

struct Drawing {
  Document d;
  EntityId add(const char* type, Given props = {}, const char* name = "") {
    d.begin("add");
    try {
      const EntityId id = d.create(type, name);
      for (auto& [k, v] : props) d.set(id, k, std::move(v));
      d.commit();
      return id;
    } catch (...) {
      if (d.inTransaction()) d.abort();
      throw;
    }
  }
  void remove(std::vector<EntityId> ids) {
    d.begin("remove");
    for (EntityId id : ids) d.remove(id);
    d.commit();
  }
  bool there(EntityId id) { return d.get(id).has_value(); }
  template <class T>
  T get(EntityId id, const char* p) {
    return std::get<T>(d.get(id)->props.at(p));
  }
};

}  // namespace

TEST(Schema9, GroupsLoseWhatIsDeleted) {
  Drawing g;
  const EntityId a = g.add("line"), b = g.add("circle"), wall = g.add("wall"), layer = g.add("layer", {}, "Other");
  const EntityId group = g.add("group", {{"members", Refs{a, b, wall}}}, "Fan");
  EXPECT_THROW(g.add("group", {{"members", Refs{a, layer}}}), Error);
  g.remove({b});
  EXPECT_EQ(g.get<Refs>(group, "members"), (Refs{a, wall}));
  g.remove({a});
  EXPECT_FALSE(g.there(group));  // one is no group
  EXPECT_TRUE(g.there(wall));
  g.d.undo();
  EXPECT_EQ(g.get<Refs>(group, "members"), (Refs{a, wall}));
  g.d.undo();
  EXPECT_EQ(g.get<Refs>(group, "members"), (Refs{a, b, wall}));
  g.remove({group});
  EXPECT_TRUE(g.there(a));
}

TEST(Schema9, DimensionsOutliveTheirStyle) {
  Drawing g;
  const EntityId style = g.add("dim_style", {{"dim_tip", std::string("tick")}, {"dim_precision", int64_t(0)}}, "Architect");
  EXPECT_THROW(g.add("dim_style", {}, "Architect"), Error);
  EXPECT_THROW(g.add("dim_style", {{"dim_text_height", 0.0}}, "None"), Error);
  EXPECT_THROW(g.add("dim_style", {{"dim_tip", std::string("star")}}, "Star"), Error);
  const EntityId dim = g.add("dimension", {{"style", Ref{style}}});
  g.remove({style});
  EXPECT_EQ(g.get<Ref>(dim, "style"), Ref{});
}

TEST(Schema9, FontsAreKeptInTheFile) {
  Drawing g;
  const auto file = media::keepFile(std::string("not checked here"));
  g.d.addFile(file);
  g.add("font", {{"media", file->id}}, "Workshop");
  EXPECT_THROW(g.add("font", {{"media", file->id}}, "Workshop"), Error);
  EXPECT_THROW(g.add("font", {{"media", std::string("../etc")}}, "Bad"), Error);
  const EntityId group = g.add("group", {{"members", Refs{g.add("line"), g.add("line")}}}, "Two");
  const auto bytes = io::serialize(g.d.snapshotForSave());
  const auto again = io::deserialize(bytes.data(), bytes.size());
  ASSERT_TRUE(again->file(file->id));
  EXPECT_EQ(std::get<Refs>(again->get(group)->props.at("members")).size(), 2u);
  EXPECT_EQ(io::serialize(again->snapshotForSave()), bytes);
}

TEST(Schema9, Schema8FilesUpgrade) {
  // Written by M7's code and never regenerated: two parts put together, on a sheet.
  std::ifstream f(AIOCAD_FIXTURES_DIR "/schema8_assembly.aiocad", std::ios::binary);
  ASSERT_TRUE(f);
  const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(f), {}};
  const auto d = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(d->list("instance").size(), 2u);
  EXPECT_EQ(std::get<std::string>(d->get(kDocumentEntity)->props.at("dim_tip")), "arrow");
  EXPECT_EQ(std::get<double>(d->get(kDocumentEntity)->props.at("dim_factor")), 1);
  EXPECT_EQ(std::get<Ref>(d->get(d->list("dimension").at(0))->props.at("style")), Ref{});
  EXPECT_EQ(std::get<std::string>(d->get(d->list("leader").at(0))->props.at("font")), "standard");
  EXPECT_EQ(std::get<std::string>(d->get(d->list("table").at(0))->props.at("font")), "standard");
  EXPECT_FALSE(d->dirty());
}

TEST(Schema9, StylesChangeHowDimensionsLook) {
  doc::Entity dim;
  dim.type = "dimension";
  dim.props = {{"kind", std::string("aligned")}, {"points", Points{{0, 0, 0}, {1234.4, 0, 0}, {600, 100, 0}}},
               {"rotation", 0.0}, {"text", std::string()}, {"style", Ref{7}}};
  doc::Entity style;
  style.type = "dim_style";
  style.props = {{"dim_tip", std::string("tick")}, {"dim_rounding", 5.0}, {"dim_suffix", std::string(" mm")}, {"dim_text_height", 20.0}};
  draw2d::DimStyle usual;
  usual.units = "cm";
  const auto find = [&](EntityId id) { return id == 7 ? &style : nullptr; };
  const auto look = draw2d::dimStyleOf(dim, usual, find);
  EXPECT_EQ(look.textHeight, 20);
  EXPECT_EQ(draw2d::dimensionText(dim, look), "123.5 mm");  // rounded in millimetres, written in centimetres
  EXPECT_EQ(draw2d::dimensionText(dim, usual), "123.44");
  // Each end is drawn as it says.
  std::map<std::string, size_t> strokes;
  for (const char* tip : {"arrow", "tick", "dot", "none"}) {
    draw2d::DimStyle s;
    s.tip = tip;
    std::vector<doc::Entity> texts;
    strokes[tip] = draw2d::dimensionMarks(dim, s, 0.1, &texts).strokes.size();
    EXPECT_EQ(texts.size(), 1u);
  }
  EXPECT_EQ(strokes["none"], 3u);  // two extension lines and the dimension line
  for (const char* tip : {"arrow", "tick", "dot"}) EXPECT_GT(strokes[tip], 4u) << tip;
}
