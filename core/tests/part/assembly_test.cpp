// SPDX-License-Identifier: GPL-3.0-or-later
// Assemblies: bodies placed by mates, as the engine keeps them.
#include <gtest/gtest.h>

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <fstream>

#include "document/box.h"
#include "document/steps.h"
#include "enclosure.h"
#include "part/describe.h"
#include "part/engine.h"
#include "part/export.h"
#include "part/import.h"
#include "part/measure.h"
#include "part/pick.h"

using namespace aiocad;
using namespace aiocad::part;

namespace {

PartPtr when(Engine& e) {
  e.waitIdle(std::chrono::milliseconds(60000));
  return e.state();
}

// Two bodies, 100 x 60 x 40 and 100 x 60 x 5 far away and beside it, and an assembly.
struct Two {
  std::shared_ptr<doc::Document> d = std::make_shared<doc::Document>();
  EntityId box = doc::addBox(*d, {0, 0, 0, 100, 60, 40}, "Box");
  EntityId lid = doc::addBox(*d, {500, 0, 0, 100, 60, 5}, "Lid");
  EntityId all = add("assembly", {});
  EntityId a = part(box, true), b = part(lid);
  Engine engine{d};

  EntityId add(const char* type, decltype(doc::Entity::props) props) {
    d->begin(type);
    const EntityId id = d->create(type);
    for (const auto& [k, v] : props) d->set(id, k, v);
    d->commit();
    return id;
  }
  EntityId part(EntityId body, bool fixed = false) {
    return add("instance", {{"owner", doc::Ref{all}}, {"body", doc::Ref{body}}, {"fixed", fixed}});
  }
  void set(EntityId id, const char* p, doc::Value v) {
    d->begin("set");
    d->set(id, p, std::move(v));
    d->commit();
  }
  // The flat face of an instance whose middle, in the body, is there.
  ShapeRef face(EntityId instance, EntityId body, double x, double y, double z) {
    const PartPtr p = when(engine);
    const Solid& s = *p->bodies.at(body);
    for (int i = 1; i <= s.faces().Extent(); ++i) {
      if (describe(s.faces()(i)).point.Distance(gp_Pnt(x, y, z)) < 1e-6) return s.refer(s.faces()(i), instance);
    }
    ADD_FAILURE() << "no such face";
    return {};
  }
  EntityId mate(const char* kind, ShapeRef x, ShapeRef y, double offset = 0) {
    return add("mate", {{"owner", doc::Ref{all}}, {"kind", std::string(kind)}, {"shapes", doc::Shapes{x, y}}, {"offset", offset}});
  }
  solver::Place at(EntityId i) { return when(engine)->assemblies.at(all)->instances.at(i).place; }
};

}  // namespace

TEST(Assembly, NewPartsGoBesideTheOthers) {
  Two t;
  const PartPtr p = when(t.engine);
  t.d->begin("another");
  const EntityId all = t.d->create("assembly");
  const EntityId a = addPart(*t.d, *p, all, t.lid), b = addPart(*t.d, *p, all, t.box), c = addPart(*t.d, *p, all, t.box);
  EXPECT_THROW(addPart(*t.d, *p, t.box, t.box), Error);
  EXPECT_THROW(addPart(*t.d, *p, all, all), Error);
  t.d->commit();
  EXPECT_TRUE(std::get<bool>(t.d->get(a)->props.at("fixed")));
  EXPECT_FALSE(std::get<bool>(t.d->get(b)->props.at("fixed")));
  EXPECT_EQ(placeIn(*t.d->get(a)), solver::Place{});
  EXPECT_NEAR(placeIn(*t.d->get(b)).at[0], 610, 1e-6);  // the lid ends at 600
  EXPECT_NEAR(placeIn(*t.d->get(c)).at[0], 731, 1e-6);  // a tenth of the 210 there are now
  EXPECT_EQ(t.d->get(b)->name, "Box");
  EXPECT_EQ(t.d->get(c)->name, "Box 2");
}

TEST(Assembly, MatesPutTheLidOn) {
  Two t;
  const uint64_t undone = t.d->lastEdit();
  const EntityId top = t.mate("against", t.face(t.a, t.box, 50, 30, 40), t.face(t.b, t.lid, 550, 30, 0));
  EXPECT_NEAR(t.at(t.b).at[2], 40, 1e-6);
  EXPECT_EQ(when(t.engine)->assemblies.at(t.all)->instances.at(t.b).freedom, 3);
  t.mate("level", t.face(t.a, t.box, 0, 30, 20), t.face(t.b, t.lid, 500, 30, 2.5));
  const EntityId front = t.mate("level", t.face(t.a, t.box, 50, 0, 20), t.face(t.b, t.lid, 550, 0, 2.5));
  PartPtr p = when(t.engine);
  AssemblyPtr s = p->assemblies.at(t.all);
  EXPECT_EQ(s->instances.at(t.b).freedom, 0);
  for (const auto& [_, m] : s->mates) EXPECT_EQ(m, "");
  EXPECT_NEAR(s->instances.at(t.b).place.at[0], -500, 1e-6);
  // The document has it there, as part of the same step to undo.
  EXPECT_EQ(placeIn(*t.d->get(t.b)), s->instances.at(t.b).place);
  EXPECT_FALSE(t.engine.busy());

  // A thicker box lifts it.
  t.d->begin("higher");
  for (const EntityId id : t.d->list("extrude")) {
    if (std::get<doc::Ref>(t.d->get(id)->props.at("body")).id == t.box) t.d->set(id, "length", 55.0);
  }
  t.d->commit();
  EXPECT_NEAR(t.at(t.b).at[2], 55, 1e-6);
  t.d->undo();
  EXPECT_NEAR(t.at(t.b).at[2], 40, 1e-6);

  // One that can't hold, then its offset is right, then suppressed.
  const EntityId more = t.mate("against", t.face(t.a, t.box, 50, 30, 40), t.face(t.b, t.lid, 550, 30, 0), 3);
  p = when(t.engine);
  EXPECT_NE(p->assemblies.at(t.all)->mates.at(more), "");
  EXPECT_EQ(p->assemblies.at(t.all)->mates.at(top), "");
  t.set(top, "suppressed", true);
  EXPECT_NEAR(t.at(t.b).at[2], 43, 1e-6);
  EXPECT_EQ(when(t.engine)->assemblies.at(t.all)->mates.at(more), "");

  // Round faces or straight edges are needed for an axis.
  t.set(front, "kind", std::string("axis"));
  EXPECT_NE(when(t.engine)->assemblies.at(t.all)->mates.at(front), "");
  while (t.d->lastEdit() != undone) t.d->undo();
  EXPECT_EQ(t.at(t.b), solver::Place{});
}

TEST(Assembly, ShowsMeasuresAndIsCutOpen) {
  Two t;
  t.mate("against", t.face(t.a, t.box, 50, 30, 40), t.face(t.b, t.lid, 550, 30, 0));
  const EntityId again = t.part(t.lid);
  t.set(again, "place", doc::Numbers{0, 0, 100, 0, 0, std::sqrt(0.5), std::sqrt(0.5)});  // a quarter turn about Z
  EXPECT_TRUE(when(t.engine)->placed.empty());
  t.engine.setAssembly(t.all);
  PartPtr p = when(t.engine);
  ASSERT_EQ(p->placed.size(), 3u);
  const BodyMesh& m = *p->placed.at(again);
  EXPECT_NEAR(m.mesh.boundsMin[1], 500, 1e-3);
  EXPECT_NEAR(m.mesh.boundsMax[0], 0, 1e-3);
  EXPECT_NEAR(m.mesh.boundsMin[2], 100, 1e-3);
  EXPECT_EQ(m.faces.at(0).of, again);
  // Faces are measured where the instance has them.
  const ShapeRef above = t.face(again, t.lid, 550, 30, 5), below = t.face(t.a, t.box, 50, 30, 40);
  EXPECT_NEAR(describe(*p, above).point.Y(), 550, 1e-6);
  EXPECT_NEAR(*measure(*p, {{"body", t.a, "", "", {}}, {"body", t.b, "", "", {}}}).distance, 400, 1e-6);
  EXPECT_GT(*measure(*p, {above, below}).distance, 65);
  EXPECT_EQ(indexOf(m, above) >= 0, true);
  // As what a placed solid says of itself.
  const SolidPtr solid = solidOf(*p, above);
  for (int i = 1; i <= solid->edges().Extent(); ++i) {
    const ShapeRef r = solid->refer(solid->edges()(i), again);
    const auto found = solid->find(r);
    ASSERT_EQ(found.shapes.size(), 1u);
    EXPECT_TRUE(found.shapes[0].IsSame(solid->edges()(i)));
  }
  EXPECT_NEAR(solid->volume(), 100 * 60 * 5, 1e-6);

  t.engine.setSection(SectionPlane{{0, 550, 0}, {0, 1, 0}});
  p = when(t.engine);
  ASSERT_TRUE(p->section);
  EXPECT_EQ(p->section->assembly, t.all);
  const BodyMeshPtr cut = p->section->meshes.at(again);
  EXPECT_NEAR(cut->mesh.boundsMax[1], 550, 1e-3);
  EXPECT_NEAR(p->section->meshes.at(t.a)->mesh.boundsMax[1], 60, 1e-3);
  for (size_t i = 0; i < cut->faces.size(); ++i) {
    if (cut->cut[i]) EXPECT_NEAR(*measure(*p, {cut->faces[i]}).area, 60 * 5, 1e-6);
  }
  t.engine.setAssembly(0);
  p = when(t.engine);
  EXPECT_TRUE(p->placed.empty());
  EXPECT_EQ(p->section->assembly, 0u);
  EXPECT_TRUE(p->section->meshes.contains(t.box));

  // Its body goes, and so does it.
  doc::steps::removeBody(*t.d, t.lid);
  p = when(t.engine);
  EXPECT_EQ(p->assemblies.at(t.all)->instances.size(), 1u);
  EXPECT_TRUE(p->assemblies.at(t.all)->mates.empty());
}

TEST(Assembly, APartIsDragged) {
  Two t;
  t.mate("against", t.face(t.a, t.box, 50, 30, 40), t.face(t.b, t.lid, 550, 30, 0));
  const solver::Place start = t.at(t.b);
  const uint64_t revision = t.d->revision();
  const auto world = [&](double x, double y, double z) { return solver::toWorld(start, {x, y, z}); };
  solver::V3 to = world(550, 30, 5);
  const solver::V3 from = to;
  for (int k = 1; k <= 20; ++k) {
    to[0] += 10, to[1] -= 5, to[2] += 20;
    t.engine.setPull(PartPull{t.b, from, to});
  }
  EXPECT_NEAR(t.at(t.b).at[0], start.at[0] + 200, 0.2);
  EXPECT_NEAR(t.at(t.b).at[1], start.at[1] - 100, 0.2);
  EXPECT_NEAR(t.at(t.b).at[2], 40, 1e-6);
  EXPECT_EQ(t.d->revision(), revision);  // the document knows nothing of it
  t.engine.setPull(std::nullopt);
  EXPECT_EQ(t.at(t.b), start);
  // What is fixed stays.
  t.engine.setPull(PartPull{t.a, {0, 0, 0}, {50, 0, 0}});
  EXPECT_EQ(t.at(t.a), solver::Place{});
}

TEST(Assembly, GoesToStepAndStl) {
  Two t;
  t.mate("against", t.face(t.a, t.box, 50, 30, 40), t.face(t.b, t.lid, 550, 30, 0));
  const EntityId again = t.part(t.lid);
  t.set(again, "place", doc::Numbers{0, 0, 100, 0, 0, std::sqrt(0.5), std::sqrt(0.5)});
  t.set(again, "colour", doc::Colour{0xFF0000FF});
  const EntityId unseen = t.part(t.box);
  t.set(unseen, "visible", false);
  t.d->begin("name");
  t.d->rename(t.b, "Lid 1"), t.d->rename(again, "Lid 2");
  t.d->commit();
  const PartPtr p = when(t.engine);
  const auto bodies = copies(exportAssembly(t.d->snapshot(), *p, t.all));
  ASSERT_EQ(bodies.size(), 3u);
  EXPECT_EQ(bodies[1].solid, bodies[2].solid);
  const std::string text = toStep(bodies, "Case");
  // The lid's shape is there once, used twice.
  size_t solids = 0;
  for (size_t i = text.find("MANIFOLD_SOLID_BREP("); i != std::string::npos; i = text.find("MANIFOLD_SOLID_BREP(", i + 1)) ++solids;
  EXPECT_EQ(solids, 2u);
  const Model back = readModel(text, "step", "case.step");
  ASSERT_EQ(back.parts.size(), 3u);
  EXPECT_EQ(back.parts[1].name, "Lid");
  EXPECT_NEAR(back.parts[2].low[1], 500, 1e-4);
  EXPECT_NEAR(back.parts[2].low[2], 100, 1e-4);
  EXPECT_NEAR(back.parts[1].low[2], 40, 1e-4);
  EXPECT_NEAR(back.parts[1].low[0], 500, 1e-4);
  EXPECT_EQ(back.parts[2].rgba, 0xFF0000FFu);
  const StlResult stl = toStl(bodies, 0.05, 0.3);
  EXPECT_EQ(stl.triangles, 36u);
  EXPECT_TRUE(stl.closed);

  // glTF: the lid's shape is there once, in two colours and places; metres.
  geom::SceneFile scene;
  scene.title = "Case";
  addTo(scene, bodies, 0.05, 0.3);
  ASSERT_EQ(scene.objects.size(), 3u);
  EXPECT_EQ(scene.shapes.size(), 3u);
  EXPECT_EQ(scene.shapes[1].mesh, scene.shapes[2].mesh);
  EXPECT_EQ(scene.triangles(), 36u);
  const std::vector<uint8_t> glb = geom::toGlb(scene);
  std::ofstream(std::string(AIOCAD_TEST_OUTPUT_DIR) + "/case.glb", std::ios::binary).write(reinterpret_cast<const char*>(glb.data()), std::streamsize(glb.size()));
  const auto u32 = [&](size_t at) { return uint32_t(glb[at]) | uint32_t(glb[at + 1]) << 8 | uint32_t(glb[at + 2]) << 16 | uint32_t(glb[at + 3]) << 24; };
  EXPECT_EQ(u32(0), 0x46546C67u);
  EXPECT_EQ(u32(8), glb.size());
  const std::string json(glb.begin() + 20, glb.begin() + 20 + long(u32(12)));
  EXPECT_NE(json.find("\"name\":\"Lid 2\""), std::string::npos);
  EXPECT_NE(json.find("\"baseColorFactor\":[1.0,0.0,0.0,1.0]"), std::string::npos) << json;
  size_t meshes = 0;
  for (size_t i = json.find("\"NORMAL\""); i != std::string::npos; i = json.find("\"NORMAL\"", i + 1)) ++meshes;
  EXPECT_EQ(meshes, 3u);  // of two shapes of points: 2 x (points, normals, corners)
  size_t accessors = 0;
  for (size_t i = json.find("\"componentType\""); i != std::string::npos; i = json.find("\"componentType\"", i + 1)) ++accessors;
  EXPECT_EQ(accessors, 6u);

  // OBJ: where they are, in mm.
  const geom::ObjFiles obj = geom::toObj(scene, "case.mtl");
  std::ofstream(std::string(AIOCAD_TEST_OUTPUT_DIR) + "/case.obj", std::ios::binary) << obj.obj;
  std::ofstream(std::string(AIOCAD_TEST_OUTPUT_DIR) + "/case.mtl", std::ios::binary) << obj.mtl;
  EXPECT_NE(obj.obj.find("\no Case/Lid_1\nusemtl colour_"), std::string::npos);
  EXPECT_NE(obj.mtl.find("newmtl colour_FF0000FF\nKd 1.0000 0.0000 0.0000"), std::string::npos);
  const geom::Triangles read = geom::readObj(obj.obj);
  EXPECT_EQ(read.corners.size(), 36u);
  const geom::ShownMesh shown = geom::toShow(read, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
  double volume = 0;
  for (const auto& b : bodies) volume += volumeOf(b.solid->shape());
  double six = 0;  // (the parts touch, so it isn't one closed mesh)
  for (const auto& t : read.corners) {
    const auto &p = read.points[t[0]], &q = read.points[t[1]], &r = read.points[t[2]];
    six += p[0] * (q[1] * r[2] - q[2] * r[1]) - p[1] * (q[0] * r[2] - q[2] * r[0]) + p[2] * (q[0] * r[1] - q[1] * r[0]);
  }
  EXPECT_NEAR(six / 6, volume, volume * 1e-6);
  EXPECT_NEAR(shown.mesh.boundsMax[0], back.parts[1].high[0], 1e-3);
  EXPECT_THROW(geom::toGlb({}), Error);
  EXPECT_THROW(geom::toObj({}, "x"), Error);
}
