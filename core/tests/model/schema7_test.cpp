// SPDX-License-Identifier: GPL-3.0-or-later
// Schema 7 (ADR-023): floors, stairs, beams, slabs, roofs and pictures, as data: what is valid, what
// goes with a floor, and the file format.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "document/building.h"
#include "document/document.h"
#include "error.h"
#include "io/aiocad_file.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

struct House {
  Document d;
  EntityId add(const char* type, std::vector<std::pair<const char*, Value>> props = {}, const char* name = "") {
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
  std::string refused(const char* type, std::vector<std::pair<const char*, Value>> props) {
    try {
      add(type, std::move(props));
    } catch (const Error& e) {
      return e.what();
    }
    return "";
  }
  EntityId level(int64_t order, double height = 3000, const char* name = "") {
    return add("level", {{"order", order}, {"height", height}}, name);
  }
};

std::vector<uint8_t> read(const char* path) {
  std::ifstream f(path, std::ios::binary);
  EXPECT_TRUE(f) << path;
  return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

}  // namespace

TEST(Schema7, FloorsLieOnEachOther) {
  House h;
  ASSERT_EQ(storeysOf(h.d).size(), 1u);
  EXPECT_EQ(storeysOf(h.d)[0].name, "Ground floor");
  const EntityId second = h.level(2, 2800, "Second"), first = h.level(1, 3000, "First"), cellar = h.level(-1, 2500),
                 deep = h.level(-2, 4000);
  auto all = storeysOf(h.d);
  ASSERT_EQ(all.size(), 5u);
  const std::vector<std::pair<EntityId, double>> want{{deep, -6500}, {cellar, -2500}, {0, 0}, {first, 3150}, {second, 6150}};
  for (size_t i = 0; i < 5; ++i) {
    EXPECT_EQ(all[i].id, want[i].first);
    EXPECT_EQ(all[i].floor, want[i].second);
  }
  EXPECT_EQ(storeyAt(all, second).name, "Second");
  EXPECT_EQ(storeyAt(all, 999).id, 0u);
  h.d.begin("higher");
  h.d.set(kDocumentEntity, "storey_height", 3500.0);
  h.d.commit();
  EXPECT_EQ(storeyAt(storeysOf(h.d), second).floor, 6500);
  EXPECT_NE(h.refused("level", {{"order", int64_t(0)}}), "");
}

TEST(Schema7, AFloorOwnsWhatIsOnIt) {
  House h;
  const EntityId up = h.level(1);
  const EntityId below = h.add("wall"), wall = h.add("wall", {{"owner", Ref{up}}});
  const EntityId door = h.add("opening", {{"owner", Ref{up}}, {"wall", Ref{wall}}});
  const EntityId line = h.add("line", {{"owner", Ref{up}}});
  const EntityId sheet = h.add("sheet"), view = h.add("view", {{"owner", Ref{sheet}}, {"kind", std::string("model")}, {"width", 100.0}, {"height", 100.0}, {"floor", Ref{up}}});
  EXPECT_EQ(h.d.listIn("wall", up), std::vector<EntityId>{wall});
  EXPECT_EQ(h.d.listIn("wall", 0), std::vector<EntityId>{below});
  EXPECT_NE(h.refused("opening", {{"wall", Ref{wall}}}).find("another floor"), std::string::npos);
  EXPECT_NE(h.refused("wall", {{"owner", Ref{sheet}}}), "");
  EXPECT_NE(h.refused("sheet", {{"owner", Ref{up}}}), "");
  h.d.begin("delete the floor");
  h.d.remove(up);
  h.d.commit();
  for (EntityId id : {wall, door, line, view}) EXPECT_FALSE(h.d.get(id)) << id;
  EXPECT_TRUE(h.d.get(below));
  EXPECT_TRUE(h.d.get(sheet));
  h.d.undo();
  for (EntityId id : {wall, door, line, view}) EXPECT_TRUE(h.d.get(id)) << id;
}

TEST(Schema7, WhatIsValid) {
  House h;
  EXPECT_NO_THROW(h.add("stair"));
  EXPECT_NO_THROW(h.add("stair", {{"kind", std::string("u")}, {"steps", int64_t(18)}, {"first", int64_t(9)}}));
  EXPECT_NE(h.refused("stair", {{"steps", int64_t(1)}}), "");
  EXPECT_NE(h.refused("stair", {{"steps", int64_t(8)}, {"first", int64_t(8)}}), "");
  EXPECT_NE(h.refused("stair", {{"width", 0.0}}), "");
  EXPECT_NO_THROW(h.add("beam"));
  EXPECT_NE(h.refused("beam", {{"end", Point{0, 0}}}), "");
  EXPECT_NO_THROW(h.add("slab", {{"top", -50.0}, {"opening", true}}));
  EXPECT_NE(h.refused("slab", {{"vertices", Points{{0, 0, 0}, {1, 0, 0}}}}), "");
  EXPECT_NE(h.refused("slab", {{"vertices", Points{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}}}), "");
  EXPECT_NE(h.refused("slab", {{"vertices", Points{{0, 0, 1}, {100, 0, 0}, {100, 100, 0}}}}), "");
  EXPECT_NO_THROW(h.add("roof"));
  EXPECT_NE(h.refused("roof", {{"pitch", 90.0}}), "");
  EXPECT_NE(h.refused("roof", {{"gables", Numbers{0.5}}}), "");
  EXPECT_NE(h.refused("roof", {{"vertices", Points{{0, 0, 0}, {100, 0, 0}, {100, 100, 0}}}, {"gables", Numbers{3}}}), "");
  EXPECT_NO_THROW(h.add("image"));
  EXPECT_NE(h.refused("image", {{"media", std::string("a")}}), "");
  EXPECT_NE(h.refused("image", {{"media", std::string(64, 'g')}}), "");
  EXPECT_NO_THROW(h.add("image", {{"media", std::string(64, 'a')}}));
  EXPECT_NO_THROW(h.add("wall", {{"height", 0.0}}));
}

TEST(Schema7, RoundTrip) {
  House h;
  const EntityId up = h.level(1, 2900, "Upstairs");
  for (const char* t : {"stair", "beam", "slab", "roof", "wall"}) h.add(t, {{"owner", Ref{up}}});
  const auto bytes = io::serialize(h.d.snapshotForSave());
  const auto again = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(again->snapshot(), h.d.snapshot());
}

TEST(Schema7, Schema6FilesUpgrade) {
  // Written by M6's code and never regenerated: a plan and a part on two sheets.
  const auto bytes = read(AIOCAD_FIXTURES_DIR "/schema6_sheets.aiocad");
  const auto d = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(d->list("wall").size(), 7u);
  EXPECT_EQ(d->list("view").size(), 5u);
  for (EntityId id : d->list("wall")) EXPECT_EQ(std::get<Ref>(d->get(id)->props.at("owner")).id, 0u);
  // The floor above would lie on the walls.
  const Entity settings = *d->get(kDocumentEntity);
  const auto number = [&](const char* p) { return std::get<double>(settings.props.at(p)); };
  EXPECT_EQ(number("storey_height"), number("wall_height") + number("slab_thickness"));
  EXPECT_FALSE(d->dirty());
}
