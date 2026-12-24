// SPDX-License-Identifier: GPL-3.0-or-later
// STEP, IGES, STL and OBJ files into a document, and out again.
#include <numbers>
#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_NurbsConvert.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRep_Builder.hxx>
#include <IGESControl_Writer.hxx>
#include <STEPControl_Writer.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Pln.hxx>

#include "geom/exchange.h"
#include "io/aiocad_file.h"
#include "part/engine.h"
#include "part/export.h"
#include "part/import.h"
#include "part/measure.h"
#include "part_test_util.h"

using namespace aiocad;
using namespace aiocad::part;
using doc::Ref;

namespace {

TopoDS_Shape plate() {  // 40 x 20 x 10 with a hole of 6 and a round corner
  Solid s = combine(raise(rect(0, 0, 40, 20), 0, 10, 1), raise({circle("1", 30, 10, 3)}, -1, 12, 2), Result::Cut, 3);
  return fillet(s, through(s, TopAbs_EDGE, {{0, 0, 5}}), 4, 4).shape();
}

std::string written(const std::function<void(const std::string&)>& write) {
  // ctest runs the tests at the same time, each in its own process.
  const std::string name = testing::UnitTest::GetInstance()->current_test_info()->name();
  const std::string path = (std::filesystem::path(testing::TempDir()) / ("aiocad_import_" + name)).string();
  write(path);
  std::ifstream in(path, std::ios::binary);
  std::stringstream all;
  all << in.rdbuf();
  in.close();
  std::remove(path.c_str());
  return all.str();
}
std::string step(const TopoDS_Shape& s) {
  std::lock_guard lock(geom::exchangeMutex());
  return written([&](const std::string& path) {
    STEPControl_Writer w;
    w.Transfer(s, STEPControl_AsIs);
    w.Write(path.c_str());
  });
}
std::string iges(const TopoDS_Shape& s, bool solids) {
  std::lock_guard lock(geom::exchangeMutex());
  return written([&](const std::string& path) {
    IGESControl_Writer w("MM", solids ? 1 : 0);
    w.AddShape(s);
    w.ComputeModel();
    w.Write(path.c_str());
  });
}
TopoDS_Shape together(const std::vector<TopoDS_Shape>& all) {
  TopoDS_Compound out;
  BRep_Builder make;
  make.MakeCompound(out);
  for (const auto& s : all) make.Add(out, s);
  return out;
}

geom::Mesh boundsOf(const PartPtr& p, EntityId id) { return p->meshes.at(id)->mesh; }

struct Import : testing::Test {
  std::shared_ptr<doc::Document> d = std::make_shared<doc::Document>();
  Engine engine{d};

  PartPtr now() {
    engine.waitIdle(std::chrono::milliseconds(60000));
    return engine.state();
  }
  EntityId firstStep() { return d->list("imported").at(0); }
  std::string messageOf(EntityId id) {
    const StepState* s = now()->step(id);
    return s ? s->message : "no step";
  }
  void set(EntityId id, const char* prop, doc::Value v) {
    d->begin("set");
    d->set(id, prop, std::move(v));
    d->commit();
  }
};

const char kTent[] =  // closed: a square and four sides that meet above it
    "v 0 0 0\nv 2 0 0\nv 2 2 0\nv 0 2 0\nv 1 1 3\nf 4 3 2 1\nf 1 2 5\nf 2 3 5\nf 3 4 5\nf 4 1 5\n";

}  // namespace

TEST_F(Import, AStepSolidIsABodyLikeAnyOther) {
  const TopoDS_Shape s = plate();
  const Model m = readModel(step(s), "step", "Halter.stp");
  ASSERT_EQ(m.parts.size(), 1u);
  EXPECT_FALSE(m.mesh);
  EXPECT_NEAR(m.parts[0].volume, volumeOf(s), 1e-6);
  EXPECT_NEAR(m.parts[0].high[0] - m.parts[0].low[0], 40, 1e-6);
  const auto ids = addModel(*d, m, {});
  ASSERT_EQ(ids.size(), 1u);
  EXPECT_EQ(d->undoLabel(), "Import");
  PartPtr p = now();
  EXPECT_EQ(messageOf(firstStep()), "");
  ASSERT_TRUE(p->bodies.at(ids[0]));
  EXPECT_NEAR(volumeOf(p->bodies.at(ids[0])->shape()), volumeOf(s), 1e-6);

  // A fillet on one of its edges stays where the part goes.
  const Solid& body = *p->bodies.at(ids[0]);
  const auto edge = body.refer(through(body, TopAbs_EDGE, {{40, 0, 5}}).at(0), ids[0]);
  d->begin("fillet");
  const EntityId round = d->create("fillet");
  d->set(round, "body", Ref{ids[0]});
  d->set(round, "edges", doc::Shapes{edge});
  d->set(round, "radius", 3.0);
  d->commit();
  p = now();
  EXPECT_EQ(messageOf(round), "");
  const double rounded = volumeOf(p->bodies.at(ids[0])->shape());
  EXPECT_NEAR(rounded, volumeOf(s) - 9 * (1 - std::numbers::pi / 4) * 10, 1e-4);
  d->begin("place");
  d->set(firstStep(), "x", 100.0);
  d->set(firstStep(), "rz", 90.0);
  d->set(firstStep(), "scale", 2.0);
  d->set(round, "radius", 6.0);
  d->commit();
  p = now();
  EXPECT_EQ(messageOf(round), "");
  EXPECT_NEAR(volumeOf(p->bodies.at(ids[0])->shape()), 8 * rounded, 1e-3);
  const geom::Mesh all = boundsOf(p, ids[0]);
  EXPECT_NEAR(all.boundsMin[0], 60, 1e-3);  // 20 deep, twice as large, turned to the left of x = 100
  EXPECT_NEAR(all.boundsMax[0], 100, 1e-3);
  EXPECT_NEAR(all.boundsMax[1], 80, 1e-3);
}

TEST_F(Import, NamesColoursAndPlacesComeBack) {
  const std::vector<ExportBody> out = {
      {1, "Nut", 0xC04020FF, std::make_shared<Solid>(raise(rect(0, 0, 10, 10), 5, 10, 1)), nullptr},
      {2, "Nut", 0, std::make_shared<Solid>(raise(rect(50, 0, 60, 10), 0, 10, 1)), nullptr},
      {3, "Bügel", 0x102030FF, std::make_shared<Solid>(raise(rect(0, 50, 10, 60), 0, 4, 1)), nullptr}};
  const Model m = readModel(toStep(out, "x"), "step", "x.step");
  ASSERT_EQ(m.parts.size(), 3u);
  EXPECT_EQ(m.parts[2].name, "Bügel");
  const auto ids = addModel(*d, m, {});
  EXPECT_EQ(d->get(ids[0])->name, "Nut");
  EXPECT_EQ(d->get(ids[1])->name, "Nut 2");
  EXPECT_EQ(d->get(ids[2])->name, "Bügel");
  EXPECT_EQ(std::get<doc::Colour>(d->get(ids[0])->props.at("colour")).rgba, 0xC04020FFu);
  PartPtr p = now();
  EXPECT_NEAR(boundsOf(p, ids[0]).boundsMin[2], 5, 1e-6);
  EXPECT_NEAR(boundsOf(p, ids[1]).boundsMin[0], 50, 1e-6);
  // Again, only one of them, put on the ground over the origin.
  const auto again = addModel(*d, m, {{2}, 1, true, "Part"});
  ASSERT_EQ(again.size(), 1u);
  EXPECT_EQ(d->get(again[0])->name, "Bügel 2");
  p = now();
  const geom::Mesh at = boundsOf(p, again[0]);
  EXPECT_NEAR(at.boundsMin[1], -5, 1e-6);
  EXPECT_NEAR(at.boundsMax[1], 5, 1e-6);
  EXPECT_NEAR(at.boundsMin[2], 0, 1e-6);
  EXPECT_EQ(d->snapshotForSave().files.size(), 1u);  // one copy of the file
  d->undo();
  EXPECT_FALSE(d->get(again[0]));
  EXPECT_THROW(addModel(*d, m, {{3}, 1, false, "Part"}), Error);
  EXPECT_THROW(addModel(*d, m, {{}, 0, false, "Part"}), Error);
}

TEST_F(Import, IgesSolidsAndSewnSurfaces) {
  const TopoDS_Shape s = plate();
  for (const bool solids : {true, false}) {
    const Model m = readModel(iges(s, solids), "iges", "x.igs");
    ASSERT_EQ(m.parts.size(), 1u) << solids;
    EXPECT_FALSE(m.parts[0].damaged);
    EXPECT_NEAR(m.parts[0].volume, volumeOf(s), 1e-3);
  }
  // A surface that encloses nothing is left out, and says so.
  const TopoDS_Shape sheet = BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, 100), gp::DZ()), 0, 10, 0, 10).Face();
  const Model m = readModel(iges(together({s, sheet}), false), "iges", "x.igs");
  EXPECT_EQ(m.parts.size(), 1u);
  EXPECT_EQ(m.loose, 1u);
}

TEST_F(Import, StepWithFreeFormSurfaces) {
  const TopoDS_Shape s = plate();
  const Model m = readModel(step(BRepBuilderAPI_NurbsConvert(s, true).Shape()), "step", "x.stp");
  ASSERT_EQ(m.parts.size(), 1u);
  const auto ids = addModel(*d, m, {});
  EXPECT_NEAR(*measure(*now(), {{"body", ids[0], "", "", {}}}).volume, volumeOf(s), 1e-2);
}

TEST_F(Import, AMeshIsShownMeasuredAndExported) {
  const Model m = readModel(kTent, "obj", "tent.obj");
  ASSERT_TRUE(m.mesh);
  EXPECT_TRUE(m.closed);
  EXPECT_EQ(m.parts[0].faces, 6u);
  const auto ids = addModel(*d, m, {{}, 25.4, true, "Part"});
  ASSERT_EQ(ids.size(), 1u);
  EXPECT_EQ(d->get(ids[0])->type, "mesh");
  EXPECT_EQ(d->get(ids[0])->name, "tent");
  PartPtr p = now();
  ASSERT_TRUE(p->meshes.contains(ids[0]));
  const doc::ShapeRef ref = p->meshes.at(ids[0])->faces.at(0);
  EXPECT_EQ(ref.kind, "body");
  const Measurement all = measure(*p, {ref});
  EXPECT_NEAR(*all.volume, 4 * std::pow(25.4, 3), 0.01);
  EXPECT_NEAR((*all.centre)[0], 0, 1e-4);
  EXPECT_NEAR((*all.centre)[2], 76.2 / 4, 1e-4);  // of a pyramid
  EXPECT_NEAR(boundsOf(p, ids[0]).boundsMin[0], -25.4, 1e-4);
  EXPECT_NEAR((*all.size)[2], 76.2, 1e-4);
  // Turned on its side, and then one that doesn't change isn't worked out again.
  set(ids[0], "rx", 90.0);
  p = now();
  EXPECT_NEAR(boundsOf(p, ids[0]).boundsMin[1], -101.6, 1e-4);
  const BodyMeshPtr shown = p->meshes.at(ids[0]);
  set(ids[0], "colour", doc::Colour{0x112233FF});
  EXPECT_EQ(now()->meshes.at(ids[0]), shown);
  const auto bodies = exportBodies(d->snapshot(), *now());
  ASSERT_EQ(bodies.size(), 1u);
  EXPECT_EQ(bodies[0].rgba, 0x112233FFu);
  const StlResult stl = toStl(copies(bodies), 0.1, 0.5);
  EXPECT_TRUE(stl.closed);
  EXPECT_EQ(stl.triangles, 6u);
  const Model back = readModel(std::string(stl.bytes.begin(), stl.bytes.end()), "stl", "x.stl");
  EXPECT_NEAR(back.parts[0].volume, 4 * std::pow(25.4, 3), 0.1);
  EXPECT_THROW(toStep(bodies, "x"), Error);  // no solid
  d->undo(), d->undo(), d->undo();
  EXPECT_TRUE(now()->meshes.empty());
}

TEST_F(Import, SavedWithTheDocument) {
  const auto solid = addModel(*d, readModel(step(plate()), "step", "x.stp"), {});
  const auto mesh = addModel(*d, readModel(kTent, "obj", "tent.obj"), {});
  const auto bytes = io::serialize(d->snapshotForSave());
  const auto loaded = std::shared_ptr<doc::Document>(io::deserialize(bytes.data(), bytes.size()));
  Engine other(loaded);
  other.waitIdle(std::chrono::milliseconds(60000));
  EXPECT_TRUE(other.state()->bodies.contains(solid[0]));
  EXPECT_TRUE(other.state()->meshes.contains(mesh[0]));
}

TEST_F(Import, WhatCantBeUsedSaysWhy) {
  for (const auto& [bytes, format] : std::vector<std::pair<std::string, std::string>>{
           {"", "step"}, {"hello", "iges"}, {"ISO-10303-21;\nHEADER;\nENDSEC;\nDATA;\nENDSEC;\nEND-ISO-10303-21;\n", "step"}, {"solid x\nendsolid", "stl"}}) {
    try {
      readModel(bytes, format, "x");
      FAIL() << format;
    } catch (const Error& e) {
      EXPECT_EQ(e.kind(), ErrorKind::Format) << e.what();
    }
  }
  EXPECT_EQ(failure([] { readModel(step(BRepBuilderAPI_MakeFace(gp_Pln(gp::Origin(), gp::DZ()), 0, 10, 0, 10).Face()), "step", "x"); }),
            "there is no solid in the file, only surfaces that enclose nothing");
  addModel(*d, readModel(step(plate()), "step", "x.stp"), {});
  EXPECT_EQ(messageOf(firstStep()), "");
  set(firstStep(), "index", int64_t(2));
  EXPECT_EQ(messageOf(firstStep()), "there is no such solid in its file");
  Progress cancelled;
  cancelled.cancel();
  EXPECT_THROW(readModel(step(plate()), "step", "x", &cancelled), Error);
}

TEST_F(Import, AHugeBallIsMeshedCoarsely) {
  const Model m = readModel(step(BRepPrimAPI_MakeSphere(1e6).Shape()), "step", "ball.stp");
  const auto ids = addModel(*d, m, {});
  const PartPtr p = now();
  EXPECT_LT(p->meshes.at(ids[0])->mesh.triangleCount(), 100000u);
}
