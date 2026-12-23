// SPDX-License-Identifier: GPL-3.0-or-later
// Schema 3: Plan mode objects (ADR-019), hatches (ADR-007 amendment) and raw records with their
// handles (ADR-013 amendment).
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>

#include "document/document.h"
#include "document/edit.h"
#include "error.h"
#include "io/aiocad_file.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

template <class F>
std::string failure(F f) {
  try {
    f();
  } catch (const Error& e) {
    return e.what();
  }
  return {};
}

// Commits one change to a fresh copy of `base` and returns the error, if any.
std::string tryCommit(void (*change)(Document&, EntityId wall)) {
  Document d;
  d.begin("wall");
  const EntityId wall = d.create("wall", "");
  d.commit();
  d.begin("change");
  return failure([&] {
    change(d, wall);
    d.commit();
  });
}

std::unique_ptr<Document> plan() {
  auto d = std::make_unique<Document>();
  d->begin("plan");
  const EntityId w1 = d->create("wall", "");
  d->set(w1, "start", Point{0, 0});
  d->set(w1, "end", Point{6096, 0});
  const EntityId w2 = d->create("wall", "");
  d->set(w2, "start", Point{6096, 0});
  d->set(w2, "end", Point{6096, 9144});
  d->set(w2, "thickness", 114.3);
  d->set(w2, "justification", std::string("left"));
  d->set(w2, "fill", std::string("ANSI31"));
  const EntityId door = d->create("opening", "");
  d->set(door, "wall", Ref{w1});
  d->set(door, "offset", 1500.0);
  d->set(door, "hinge", std::string("end"));
  const EntityId win = d->create("opening", "");
  d->set(win, "wall", Ref{w2});
  d->set(win, "kind", std::string("sliding_window"));
  d->set(win, "width", 1200.0);
  d->set(win, "height", 1200.0);
  d->set(win, "sill", 900.0);
  const EntityId room = d->create("room", "Bedroom");
  d->set(room, "label", Point{3000, 4000});
  d->set(room, "finish", std::string("vitrified tiles"));
  const EntityId col = d->create("column", "");
  d->set(col, "shape", std::string("round"));
  d->create("north_arrow", "");
  const EntityId plot = d->create("plot", "");
  d->set(plot, "setbacks", Numbers{3000, 1500, 1000, 1000});
  const EntityId h = d->create("hatch", "");
  d->set(h, "vertices",
         Points{{0, 0, 0}, {1000, 0, 0}, {1000, 1000, 0}, {0, 1000, 0}, {400, 400, 0}, {600, 400, 1}});
  d->set(h, "loops", Numbers{4, 2});  // a square with a round hole (two half-circle arcs)
  d->set(h, "pattern", std::string("USER"));
  d->set(h, "pattern_lines", Numbers{45, 0, 0, 0, 3.175, 0, 0, 0, 0, 0, 6.35, 2, 3, -1});
  d->set(kDocumentEntity, "north_angle", 180.0);
  d->commit();
  return d;
}

}  // namespace

TEST(Schema3, PlanObjectsAreUnnamedExceptRooms) {
  auto d = plan();
  for (const char* type : {"wall", "opening", "column", "plot", "north_arrow", "hatch"}) {
    for (EntityId id : d->list(type)) EXPECT_EQ(d->get(id)->name, "") << type;
  }
  EXPECT_EQ(d->get(d->list("room")[0])->name, "Bedroom");
  // Plan objects get the current layer, like drawing entities.
  for (EntityId id : d->list("wall")) EXPECT_EQ(std::get<Ref>(d->get(id)->props.at("layer")).id, kDefaultLayer);
}

TEST(Schema3, InvalidPlanObjectsAreRejected) {
  EXPECT_NE(tryCommit([](Document& d, EntityId w) { d.set(w, "end", Point{0, 0}); }).find("same point"),
            std::string::npos);
  EXPECT_NE(tryCommit([](Document& d, EntityId) { d.create("opening", ""); }).find("missing entity"),
            std::string::npos);
  EXPECT_NE(tryCommit([](Document& d, EntityId w) {
              const EntityId o = d.create("opening", "");
              d.set(o, "wall", Ref{w});
              d.set(o, "kind", std::string("trapdoor"));
            }).find("trapdoor"),
            std::string::npos);
  EXPECT_NE(tryCommit([](Document& d, EntityId) {
              d.set(d.create("plot", ""), "vertices", Points{{0, 0, 0}, {1, 0, 0}});
            }).find("at least 3"),
            std::string::npos);
  EXPECT_NE(tryCommit([](Document& d, EntityId) {
              d.set(d.create("plot", ""), "setbacks", Numbers{1, 2});
            }).find("one setback per"),
            std::string::npos);
  EXPECT_NE(tryCommit([](Document& d, EntityId) {
              d.set(d.create("plot", ""), "setbacks", Numbers{1, 2, -3, 4});
            }).find("setback"),
            std::string::npos);
  EXPECT_NE(tryCommit([](Document& d, EntityId) {
              d.set(d.create("hatch", ""), "loops", Numbers{3});
            }).find("add up"),
            std::string::npos);
  EXPECT_NE(tryCommit([](Document& d, EntityId) {
              d.set(d.create("hatch", ""), "loops", Numbers{});
            }).find("boundary"),
            std::string::npos);
  EXPECT_NE(tryCommit([](Document& d, EntityId) {
              d.set(d.create("hatch", ""), "pattern_lines", Numbers{45, 0, 0, 0, 3.175, 4, 1});
            }).find("pattern lines"),
            std::string::npos);
  EXPECT_NE(tryCommit([](Document& d, EntityId w) { d.set(w, "thickness", 0.0); }).find("thickness"),
            std::string::npos);
}

TEST(Schema3, AWallWithOpeningsCantBeRemovedAlone) {
  // The UI removes a wall's openings with it; the document refuses a dangling host.
  auto d = plan();
  const EntityId w1 = d->list("wall")[0];
  d->begin("remove");
  EXPECT_FALSE(failure([&] {
                 d->remove(w1);
                 d->commit();
               }).empty());
  d->begin("remove with openings");
  d->remove(d->list("opening")[0]);
  d->remove(w1);
  d->commit();
  EXPECT_EQ(d->list("wall").size(), 1u);
}

TEST(Schema3, SavedAndReadBack) {
  auto d = plan();
  const auto bytes = io::serialize(d->snapshotForSave());
  auto back = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(back->snapshot(), d->snapshot());
  EXPECT_EQ(io::serialize(back->snapshotForSave()), bytes);  // deterministic
}

TEST(Schema3, Schema2FilesUpgrade) {
  // Written by M2's code (drawing_test's `everything()`) and never regenerated.
  std::ifstream f(AIOCAD_FIXTURES_DIR "/schema2_drawing.aiocad", std::ios::binary);
  ASSERT_TRUE(f) << "fixture missing";
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  auto d = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(d->list("line").size(), 2u);  // one in model space, one in the block
  EXPECT_EQ(d->list("dxf_raw").size(), 1u);
  EXPECT_EQ(std::get<double>(d->get(kDocumentEntity)->props.at("north_angle")), 90);
  EXPECT_EQ(std::get<double>(d->get(kDocumentEntity)->props.at("wall_thickness")), 230);
  EXPECT_EQ(std::get<bool>(d->get(kDocumentEntity)->props.at("auto_dimensions")), true);
  EXPECT_EQ(std::get<std::string>(d->get(d->list("dxf_raw")[0])->props.at("handle")), "");
  EXPECT_EQ(std::get<std::string>(d->get(d->list("block")[0])->props.at("source")), "");
  EXPECT_FALSE(d->dirty());
}

TEST(Schema3, HatchesTransformWithTheirPattern) {
  auto d = plan();
  const EntityId h = d->list("hatch")[0];
  d->begin("angle");
  d->set(h, "angle", 30.0);
  d->commit();
  // Mirror about the Y axis, then move by (10, 0).
  const geom2d::Affine m = geom2d::Affine::scale(-1, 1).then(geom2d::Affine::translate({10, 0}));
  edit::transform(*d, {h}, m, false);
  const Entity e = *d->get(h);
  const Points& v = std::get<Points>(e.props.at("vertices"));
  ASSERT_EQ(v.size(), 6u);
  EXPECT_EQ(v[1].x, -990);
  EXPECT_EQ(v[1].y, 0);
  EXPECT_EQ(v[5].w, -1);  // the hole's arcs turn the other way
  EXPECT_NEAR(std::get<double>(e.props.at("angle")), 150, 1e-9);  // 180 - 30
  const Numbers& lines = std::get<Numbers>(e.props.at("pattern_lines"));
  EXPECT_NEAR(lines[0], 135, 1e-9);   // 180 - 45
  EXPECT_NEAR(lines[1], 10, 1e-9);    // the base point moved
  EXPECT_NEAR(lines[3], 0, 1e-9);     // the offset vector mirrored (it was (0, 3.175))
  EXPECT_NEAR(lines[4], 3.175, 1e-9);
  EXPECT_EQ(std::get<Numbers>(e.props.at("loops")), (Numbers{4, 2}));

  // Scaling scales the pattern and its dashes.
  edit::transform(*d, {h}, geom2d::Affine::scale(2, 2), false);
  EXPECT_NEAR(std::get<double>(d->get(h)->props.at("scale")), 2, 1e-12);
  const Numbers l2 = std::get<Numbers>(d->get(h)->props.at("pattern_lines"));
  EXPECT_NEAR(l2[10], 12.7, 1e-9);  // the second family's offset, 6.35 before
  EXPECT_EQ(l2[11], 2);              // its dash count
  EXPECT_NEAR(l2[12], 6, 1e-9);      // and its dashes, 3 and -1 before
  EXPECT_NEAR(l2[13], -2, 1e-9);
}
