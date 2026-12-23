// SPDX-License-Identifier: GPL-3.0-or-later
// Writes valid seed inputs for the fuzzers: aiocad_fuzz_seed <corpus-dir>
#include <cstdio>
#include <fstream>
#include <string>

#include "document/document.h"
#include "io/aiocad_file.h"

using namespace aiocad::doc;

namespace {

void write(const std::string& path, const std::string& bytes) {
  std::ofstream(path, std::ios::binary) << bytes;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s <corpus-dir>\n", argv[0]);
    return 2;
  }
  const std::string dir = argv[1];
  Document empty;
  Document full;
  full.begin("seed");
  const EntityId l = full.create("layer", "Walls");
  full.set(l, "colour", Colour{0x112233FF});
  for (int i = 0; i < 3; ++i) {
    const EntityId b = full.create("box");
    full.set(b, "width", 10.0 + i);
    full.set(b, "x", -5.5 * i);
    full.set(b, "layer", Ref{l});
  }
  full.set(kDocumentEntity, "units", std::string("ft-in"));
  full.rename(kDocumentEntity, "Seed ⌂");
  full.commit();
  // Schema 2: one of every drawing entity, a variable and a binding.
  Document drawing;
  drawing.begin("seed");
  const EntityId v = drawing.create("variable", "wall_t");
  drawing.set(v, "expression", std::string("9\""));
  const EntityId c = drawing.create("circle");
  drawing.setExpression(c, "radius", "wall_t * 2");
  const EntityId pl = drawing.create("polyline");
  drawing.set(pl, "vertices", Points{{0, 0, 0}, {10, 0, 0.5}, {10, 10, 0}});
  drawing.set(pl, "closed", true);
  for (const char* t : {"point", "line", "arc", "ellipse", "spline", "text", "dimension", "dxf_raw"}) drawing.create(t);
  const EntityId blk = drawing.create("block", "door");
  const EntityId inBlock = drawing.create("line");
  drawing.set(inBlock, "owner", Ref{blk});
  const EntityId ins = drawing.create("insert");
  drawing.set(ins, "block", Ref{blk});
  drawing.commit();
  // Schema 3: a plan (walls, openings, a room, a column, a plot, a north arrow) and a hatch.
  Document planDoc;
  planDoc.begin("seed");
  const EntityId w1 = planDoc.create("wall");
  const EntityId w2 = planDoc.create("wall");
  planDoc.set(w2, "start", Point{3000, 0});
  planDoc.set(w2, "end", Point{3000, 4000});
  planDoc.set(w2, "justification", std::string("left"));
  const EntityId door = planDoc.create("opening");
  planDoc.set(door, "wall", Ref{w1});
  const EntityId win = planDoc.create("opening");
  planDoc.set(win, "wall", Ref{w2});
  planDoc.set(win, "kind", std::string("window"));
  planDoc.set(win, "sill", 900.0);
  planDoc.set(planDoc.create("room", "Kitchen"), "label", Point{1500, 2000});
  for (const char* t : {"column", "plot", "north_arrow"}) planDoc.create(t);
  const EntityId h = planDoc.create("hatch");
  planDoc.set(h, "vertices", Points{{0, 0, 0}, {10, 0, 0}, {10, 10, 0}, {0, 10, 0}, {4, 4, 0}, {6, 4, 1}});
  planDoc.set(h, "loops", Numbers{4, 2});
  planDoc.set(h, "pattern", std::string("ANSI31"));
  planDoc.commit();
  // Schema 4: a line and a rounded corner with constraints, driving dimensions and a hatch on them.
  Document rules;
  rules.begin("seed");
  const EntityId line = rules.create("line");
  const EntityId ring = rules.create("circle");
  rules.set(ring, "centre", Point{100, 50});
  const EntityId corner = rules.create("polyline");
  rules.set(corner, "vertices", Points{{0, 0, 0}, {-40, 0, -0.41421356237309503}, {-50, 10, 0}, {-50, 60, 0}});
  const auto constrain = [&](const char* kind, Anchors a) {
    const EntityId id = rules.create("constraint");
    rules.set(id, "kind", std::string(kind));
    rules.set(id, "anchors", std::move(a));
  };
  constrain("horizontal", {{line, ""}});
  constrain("coincident", {{line, "start"}, {corner, "v0"}});
  constrain("tangent", {{line, ""}, {ring, ""}});
  constrain("perpendicular", {{corner, "s0"}, {corner, "s2"}});
  const EntityId dim = rules.create("dimension");
  rules.set(dim, "anchors", Anchors{{line, ""}});
  rules.set(dim, "driving", true);
  rules.set(dim, "length", 100.0);
  const EntityId dia = rules.create("dimension");
  rules.set(dia, "kind", std::string("diameter"));
  rules.set(dia, "points", Points{{50, 50, 0}, {150, 50, 0}, {160, 50, 0}});
  rules.set(dia, "anchors", Anchors{{ring, ""}});
  const EntityId fill = rules.create("hatch");
  rules.set(fill, "vertices", Points{{150, 50, 1}, {50, 50, 1}});
  rules.set(fill, "loops", Numbers{2});
  rules.set(fill, "anchors", Anchors{{ring, ""}});
  rules.commit();
  int n = 0;
  for (const Document* d : {&empty, &full, &drawing, &planDoc, &rules}) {
    const auto snap = d->snapshotForSave();
    const auto bytes = aiocad::io::serialize(snap);
    write(dir + "/load/seed" + std::to_string(n) + ".aiocad", std::string(bytes.begin(), bytes.end()));
    write(dir + "/json/seed" + std::to_string(n) + ".json", aiocad::io::documentJson(snap));
    ++n;
  }
  return 0;
}
