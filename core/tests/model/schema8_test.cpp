// SPDX-License-Identifier: GPL-3.0-or-later
// Schema 8 (ADR-024): holes, patterns, sweeps, lofts, drafts, imported parts and assemblies, as data:
// what is valid, what goes with what, and the file format.
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "document/document.h"
#include "document/steps.h"
#include "error.h"
#include "io/aiocad_file.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

using Given = std::vector<std::pair<const char*, Value>>;

struct Part {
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
  std::string refused(const char* type, Given props) {
    try {
      add(type, std::move(props));
    } catch (const Error& e) {
      return e.what();
    }
    return "";
  }
  EntityId extrude(EntityId body, const char* result = "new") {
    return add("extrude", {{"sketch", Ref{add("sketch")}}, {"body", Ref{body}}, {"result", std::string(result)}});
  }
  bool there(EntityId id) { return d.get(id).has_value(); }
};

const std::string kFile(64, 'a');

}  // namespace

TEST(Schema8, HolesAreChecked) {
  Part p;
  const EntityId body = p.add("body"), sketch = p.add("sketch");
  const Given base{{"sketch", Ref{sketch}}, {"body", Ref{body}}};
  const auto with = [&](Given more) {
    Given all = base;
    all.insert(all.end(), more.begin(), more.end());
    return p.refused("hole", all);
  };
  EXPECT_EQ(with({}), "");
  EXPECT_EQ(with({{"kind", std::string("counterbore")}}), "");
  EXPECT_NE(with({{"kind", std::string("counterbore")}, {"head_diameter", 5.0}}), "");
  EXPECT_NE(with({{"kind", std::string("counterbore")}, {"extent", std::string("depth")}, {"depth", 5.0}}), "");
  EXPECT_NE(with({{"kind", std::string("countersink")}, {"extent", std::string("depth")}, {"depth", 2.0}}), "");
  EXPECT_EQ(with({{"kind", std::string("countersink")}, {"extent", std::string("depth")}, {"depth", 3.0}}), "");
  EXPECT_NE(with({{"diameter", 0.0}}), "");
  EXPECT_NE(with({{"tip", 181.0}}), "");
}

TEST(Schema8, PatternsRepeatStepsOfTheirBody) {
  Part p;
  const EntityId body = p.add("body"), other = p.add("body");
  const EntityId first = p.extrude(body), rib = p.extrude(body, "add"), far = p.extrude(other);
  const auto with = [&](Refs steps, Given more = {}) {
    more.push_back({"body", Ref{body}});
    more.push_back({"steps", std::move(steps)});
    return p.refused("pattern", more);
  };
  EXPECT_EQ(with({}), "");  // the whole body
  EXPECT_EQ(with({first, rib}), "");
  EXPECT_NE(with({rib, rib}), "");
  EXPECT_NE(with({far}), "");
  EXPECT_NE(with({body}), "");
  EXPECT_NE(with({rib}, {{"count", int64_t(1)}}), "");
  EXPECT_EQ(with({rib}, {{"count", int64_t(1)}, {"count2", int64_t(2)}}), "");
  EXPECT_NE(with({rib}, {{"count", int64_t(100)}, {"count2", int64_t(100)}}), "");
  EXPECT_EQ(with({rib}, {{"kind", std::string("circular")}, {"count", int64_t(100)}, {"count2", int64_t(100)}}), "");
  EXPECT_NE(with({rib}, {{"axis", std::string("shape")}}), "");
}

TEST(Schema8, WhatIsRepeatedMayGo) {
  Part p;
  const EntityId body = p.add("body");
  p.extrude(body);
  const EntityId a = p.extrude(body, "add"), b = p.extrude(body, "cut");
  const EntityId both = p.add("pattern", {{"body", Ref{body}}, {"steps", Refs{a, b}}});
  const EntityId one = p.add("mirror", {{"body", Ref{body}}, {"steps", Refs{b}}});
  EXPECT_THROW(steps::move(p.d, both, a), Error);
  EXPECT_EQ(steps::uses(p.d, one), (std::vector<EntityId>{p.d.list("extrude")[0], b}));  // the body's first step too
  steps::remove(p.d, {b});
  EXPECT_TRUE(p.there(both));
  EXPECT_FALSE(p.there(one));
  EXPECT_EQ(std::get<Refs>(p.d.get(both)->props.at("steps")), Refs{a});
  steps::remove(p.d, {a});
  EXPECT_FALSE(p.there(both));
  p.d.undo();
  p.d.undo();
  EXPECT_EQ(std::get<Refs>(p.d.get(both)->props.at("steps")), (Refs{a, b}));
}

TEST(Schema8, SweepsAndLoftsNeedTheirSketches) {
  Part p;
  const EntityId body = p.add("body"), tube = p.add("body"), s1 = p.add("sketch"), s2 = p.add("sketch"), s3 = p.add("sketch");
  EXPECT_NE(p.refused("sweep", {{"sketch", Ref{s1}}, {"path", Ref{s1}}, {"body", Ref{body}}}), "");
  EXPECT_NE(p.refused("loft", {{"sections", Refs{s1}}, {"body", Ref{body}}}), "");
  EXPECT_NE(p.refused("loft", {{"sections", Refs{s1, s1}}, {"body", Ref{body}}}), "");
  const EntityId sweep = p.add("sweep", {{"sketch", Ref{s1}}, {"path", Ref{s2}}, {"body", Ref{tube}}});
  const EntityId loft = p.add("loft", {{"sections", Refs{s1, s3}}, {"body", Ref{body}}});
  EXPECT_THROW(steps::move(p.d, s2, kNoEntity), Error);  // the sweep needs it
  EXPECT_EQ(steps::goWith(p.d, {s2}), (std::vector<EntityId>{s2, sweep}));
  steps::removeBody(p.d, body);
  EXPECT_FALSE(p.there(loft));
  EXPECT_FALSE(p.there(s3));
  EXPECT_TRUE(p.there(s1));  // the sweep's
}

TEST(Schema8, AssembliesHoldPartsTogether) {
  Part p;
  const EntityId lid = p.add("body"), box = p.add("body"), all = p.add("assembly"), other = p.add("assembly");
  const auto put = [&](EntityId body, EntityId in) { return p.add("instance", {{"owner", Ref{in}}, {"body", Ref{body}}}); };
  const EntityId a = put(box, all), b = put(lid, all), c = put(lid, other);
  const auto on = [](EntityId x, EntityId y) { return Shapes{{"face", x, "7/end", "", {}}, {"face", y, "9/start", "", {}}}; };
  const auto mate = [&](Shapes s) { return p.refused("mate", {{"owner", Ref{all}}, {"shapes", std::move(s)}}); };
  EXPECT_EQ(mate(on(a, b)), "");
  EXPECT_NE(mate(on(a, a)), "");
  EXPECT_NE(mate(on(a, c)), "");
  EXPECT_NE(p.refused("instance", {{"owner", Ref{all}}, {"body", Ref{lid}}, {"place", Numbers{0, 0, 0, 0, 0, 0, 2}}}), "");
  const EntityId held = p.d.list("mate").at(0);
  // A view of it, and a list of its parts.
  const EntityId sheet = p.add("sheet");
  EXPECT_NE(p.refused("view", {{"owner", Ref{sheet}}, {"kind", std::string("assembly")}}), "");
  EXPECT_NE(p.refused("view", {{"owner", Ref{sheet}}, {"assembly", Ref{all}}}), "");
  const EntityId view = p.add("view", {{"owner", Ref{sheet}}, {"kind", std::string("assembly")}, {"assembly", Ref{all}}, {"hidden", Refs{b}}});
  const EntityId table = p.add("table", {{"owner", Ref{sheet}}, {"source", std::string("assembly")}, {"of", Ref{all}}});
  // A body goes with its places in assemblies, and what held them.
  steps::removeBody(p.d, lid);
  EXPECT_FALSE(p.there(b));
  EXPECT_FALSE(p.there(c));
  EXPECT_FALSE(p.there(held));
  EXPECT_TRUE(p.there(a));
  EXPECT_TRUE(std::get<Refs>(p.d.get(view)->props.at("hidden")).empty());
  p.d.begin("no assembly");
  p.d.remove(all);
  p.d.commit();
  EXPECT_FALSE(p.there(a));
  EXPECT_FALSE(p.there(view));
  EXPECT_EQ(std::get<std::string>(p.d.get(table)->props.at("source")), "");
}

TEST(Schema8, ImportedFilesAreKeptOnce) {
  Part p;
  const std::string text = "ISO-10303-21;\n" + std::string(10000, 'x');
  const auto file = media::keepFile(text);
  p.d.addFile(file);
  p.d.addFile(media::keepFile("nobody uses this"));
  for (int i = 1; i <= 2; ++i) {
    p.add("imported", {{"body", Ref{p.add("body")}}, {"media", file->id}, {"index", int64_t(i)}});
  }
  EXPECT_NE(p.refused("imported", {{"body", Ref{p.add("body")}}, {"media", std::string("../x")}}), "");
  const auto snap = p.d.snapshotForSave();
  EXPECT_EQ(snap.files.size(), 1u);
  const auto bytes = io::serialize(snap);
  EXPECT_LT(bytes.size(), 5000u);  // compressed
  const auto again = io::deserialize(bytes.data(), bytes.size());
  ASSERT_TRUE(again->file(file->id));
  EXPECT_EQ(again->file(file->id)->bytes, text);
  EXPECT_EQ(io::serialize(again->snapshotForSave()), bytes);
  EXPECT_THROW(media::keepFile(""), Error);
}

TEST(Schema8, Schema7FilesUpgrade) {
  // Written by M6b's code and never regenerated: a part on a sheet.
  std::ifstream f(AIOCAD_FIXTURES_DIR "/schema7_part.aiocad", std::ios::binary);
  ASSERT_TRUE(f);
  const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(f), {}};
  const auto d = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(d->list("view").size(), 4u);
  EXPECT_EQ(std::get<double>(d->get(d->list("body").at(0))->props.at("density")), 0);
  EXPECT_EQ(std::get<std::string>(d->get(d->list("leader").at(0))->props.at("note")), "");
  EXPECT_FALSE(d->dirty());
}
