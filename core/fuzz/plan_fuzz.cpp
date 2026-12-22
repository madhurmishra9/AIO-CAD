// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes the plan engine (ADR-019) with arbitrary layouts: walls on a coarse grid (so ends meet,
// cross and overlap often), any thickness and justification, openings, columns and a plot. The
// engine must not crash, and every area and outline it returns must be finite.
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "document/document.h"
#include "plan/drawing.h"
#include "plan/mesh.h"
#include "plan/walk.h"
#include "plan/plan.h"

using namespace aiocad::plan;

namespace {

struct Reader {
  const uint8_t* p;
  size_t n;
  uint8_t byte() { return n ? (--n, *p++) : 0; }
  int16_t i16() { return int16_t(byte() | (byte() << 8)); }
  // A coordinate: a 500 mm grid most of the time, sometimes a little off it.
  double coord() {
    const uint8_t k = byte();
    double v = (k % 32) * 500.0 - 8000;
    if (k & 0x80) v += i16() / 64.0;
    return v;
  }
};

void mustBeFinite(double v) {
  if (!std::isfinite(v)) __builtin_trap();
}
void mustBeFinite(const Ring& r) {
  for (Vec2 v : r) mustBeFinite(v.x), mustBeFinite(v.y);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  Reader r{data, size};
  Input in;
  aiocad::doc::EntityId id = 1;
  const int walls = r.byte() % 40;
  for (int i = 0; i < walls; ++i) {
    Wall w;
    w.id = id++;
    w.start = {r.coord(), r.coord()};
    w.end = {r.coord(), r.coord()};
    w.thickness = 1 + r.byte() * 2.0;
    w.justification = Wall::Justification(r.byte() % 3);
    in.walls.push_back(w);
  }
  const int openings = r.byte() % 16;
  for (int i = 0; i < openings; ++i) {
    Opening o;
    o.id = id++;
    o.wall = 1 + r.byte() % (walls + 1);
    o.offset = r.i16();
    o.width = 1 + r.byte() * 20.0;
    in.openings.push_back(o);
  }
  const int columns = r.byte() % 8;
  for (int i = 0; i < columns; ++i) {
    Column c;
    c.id = id++;
    c.centre = {r.coord(), r.coord()};
    c.round = r.byte() & 1;
    c.width = 1 + r.byte() * 4.0;
    c.depth = 1 + r.byte() * 4.0;
    c.rotation = r.byte() * 360.0 / 256;
    in.columns.push_back(c);
  }
  const int rooms = r.byte() % 6;
  for (int i = 0; i < rooms; ++i) in.rooms.push_back({id++, "r", {r.coord(), r.coord()}});
  const int plot = r.byte() % 8;
  for (int i = 0; i < plot; ++i) in.plot.push_back({r.coord() * 2, r.coord() * 2});

  const Plan p = build(in);
  for (const auto& g : p.walls) mustBeFinite(g.outline);
  for (const auto& reg : p.mass) mustBeFinite(reg.outer);
  for (const auto& s : p.spaces) {
    mustBeFinite(s.carpetArea);
    mustBeFinite(s.builtUpArea);
    mustBeFinite(s.perimeter);
    mustBeFinite(s.builtUp);
    if (s.carpetArea < -1e-6) __builtin_trap();
  }
  mustBeFinite(p.floorBuiltUpArea);
  const Schedule sch = schedule(p);
  mustBeFinite(sch.builtUpArea);

  // The symbols, through a scene holding the objects.
  aiocad::draw2d::Scene scene;
  auto put = [&](aiocad::doc::EntityId eid, const char* type) {
    aiocad::doc::Entity e;
    e.id = eid;
    e.type = type;
    e.props["layer"] = aiocad::doc::Ref{aiocad::doc::kDefaultLayer};
    scene.put(e);
  };
  for (const auto& w : in.walls) put(w.id, "wall");
  for (const auto& o : in.openings) put(o.id, "opening");
  for (const auto& c : in.columns) put(c.id, "column");
  for (const auto& rm : in.rooms) put(rm.id, "room");
  for (const auto& dr : draw(scene, in, p, {})) {
    for (const auto& part : dr.item.parts) {
      for (const auto& s : part.strokes) mustBeFinite(s);
      for (const auto& f : part.fills) {
        for (const auto& ring : f) mustBeFinite(ring);
      }
    }
  }
  // The 3D preview: finite, and whole triangles indexing real vertices.
  const aiocad::plan::Model3D m = aiocad::plan::model3d(in, p, {}, 150);
  for (const auto& mesh : m.parts) {
    if (mesh.indices.size() % 3 != 0 || mesh.positions.size() != mesh.normals.size()) __builtin_trap();
    for (float v : mesh.positions) {
      if (!std::isfinite(v)) __builtin_trap();
    }
    for (uint32_t i : mesh.indices) {
      if (size_t(i) * 3 >= mesh.positions.size()) __builtin_trap();
    }
  }
  // Walking: a few steps from the start in each direction stay finite.
  const aiocad::plan::Obstacles obstacles = aiocad::plan::obstaclesOf(in, p);
  aiocad::plan::Vec2 at = aiocad::plan::walkStart(p);
  for (aiocad::plan::Vec2 step : {aiocad::plan::Vec2{3000, 0}, {0, 3000}, {-2500, -2500}, {1, 0}}) {
    at = aiocad::plan::walkStep(obstacles, at, step);
    if (!std::isfinite(at.x) || !std::isfinite(at.y)) __builtin_trap();
  }
  return 0;
}
