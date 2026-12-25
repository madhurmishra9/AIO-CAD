// SPDX-License-Identifier: GPL-3.0-or-later
// Writes valid seed inputs for the fuzzers: aiocad_fuzz_seed <corpus-dir>
#include <cstdio>
#include <fstream>
#include <string>

#include "document/box.h"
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
    const EntityId b = addBox(full, {-5.5 * i, 0, 0, 10.0 + i});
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
  // Schema 5: a sketch, extruded and rounded, a projected line and a sketch on a face.
  Document part;
  part.begin("seed");
  const EntityId sk = part.create("sketch");
  const EntityId outline = part.create("polyline");
  part.set(outline, "owner", Ref{sk});
  part.set(outline, "vertices", Points{{0, 0, 0}, {40, 0, 0}, {40, 30, 0}, {0, 30, 0}});
  part.set(outline, "closed", true);
  const EntityId body = part.create("body");
  const EntityId ex = part.create("extrude");
  part.set(ex, "sketch", Ref{sk});
  part.set(ex, "body", Ref{body});
  part.set(ex, "areas", Shapes{{"area", sk, "4:s0+", "", {}}});
  const EntityId fi = part.create("fillet");
  part.set(fi, "body", Ref{body});
  part.set(fi, "edges", Shapes{{"edge", body, "6/4:s0&6/4:s1", "6/end", {1, 40, 0, 5, 10, 0, 0, 1}}});
  const EntityId on = part.create("sketch");
  part.set(on, "plane", std::string("face"));
  part.set(on, "face", Shapes{{"face", body, "6/end", "", {}}});
  const EntityId copy = part.create("line");
  part.set(copy, "owner", Ref{on});
  const EntityId pr = part.create("projection");
  part.set(pr, "anchors", Anchors{{copy, ""}});
  part.set(pr, "source", Shapes{{"edge", body, "6/4:s0&6/end", "", {}}});
  const EntityId at = part.create("constraint");
  part.set(at, "anchors", Anchors{{outline, "v0"}, {sk, "origin"}});
  double order = 0;
  for (EntityId id : {sk, ex, fi, on}) part.set(id, "order", ++order);
  part.set(kDocumentEntity, "rollback", Ref{on});
  // Schema 6: a sheet with a view of the part, one beside it, a section, and what goes on them.
  const EntityId sheet = part.create("sheet"), front = part.create("view"), beside = part.create("view"),
                 cut = part.create("view"), plan = part.create("view");
  for (EntityId v : {front, beside, cut, plan}) {
    part.set(v, "owner", Ref{sheet});
  }
  for (EntityId v : {beside, cut}) part.set(v, "parent", Ref{front});
  part.set(beside, "align", std::string("horizontal"));
  part.set(beside, "axes", Numbers{0, -1, 0, 0, 0, 1});
  part.set(cut, "cut", Points{{20, 0, 0}, {20, 10, 0}});
  part.set(cut, "letter", std::string("A"));
  part.set(plan, "kind", std::string("model"));
  part.set(plan, "width", 100.0);
  part.set(plan, "height", 80.0);
  part.set(plan, "hidden", Refs{kDefaultLayer, body});
  const Shapes edge{{"edge", body, "6/4:s0&6/end", "", {}}};
  for (const char* t : {"dimension", "leader", "centre_mark"}) {
    const EntityId id = part.create(t);
    part.set(id, "owner", Ref{sheet});
    part.set(id, "view", Ref{front});
    part.set(id, "shapes", edge);
  }
  const EntityId table = part.create("table"), title = part.create("block", "title"), field = part.create("field"),
                 filled = part.create("insert");
  part.set(table, "owner", Ref{sheet});
  part.set(table, "cells", Strings{"No.", "Part", "1", "Lid"});
  part.set(field, "owner", Ref{title});
  part.set(filled, "owner", Ref{sheet});
  part.set(filled, "block", Ref{title});
  part.set(filled, "fields", Strings{"FIELD", "Lid"});
  // Schema 8: one of each new step, a mesh and an assembly on a sheet.
  const EntityId more = part.create("sketch"), hole = part.create("hole"), row = part.create("pattern"), twin = part.create("mirror"),
                 slant = part.create("draft"), swept = part.create("body"), sweep = part.create("sweep"), lofted = part.create("body"),
                 loft = part.create("loft"), given = part.create("body"), import = part.create("imported"), mesh = part.create("mesh");
  const std::string file = part.addFile(aiocad::media::keepFile("ISO-10303-21;"));
  part.set(kDocumentEntity, "rollback", Ref{});
  for (EntityId id : {hole, row, twin, slant}) part.set(id, "body", Ref{body});
  part.set(hole, "sketch", Ref{more});
  part.set(row, "steps", Refs{hole});
  part.set(twin, "steps", Refs{hole, row});
  part.set(slant, "faces", Shapes{{"face", body, "6/4:s0", "", {}}});
  part.set(sweep, "sketch", Ref{sk}), part.set(sweep, "path", Ref{more}), part.set(sweep, "body", Ref{swept});
  part.set(loft, "sections", Refs{sk, more}), part.set(loft, "body", Ref{lofted});
  part.set(import, "body", Ref{given});
  for (EntityId id : {import, mesh}) part.set(id, "media", file);
  const EntityId all = part.create("assembly"), a = part.create("instance"), b = part.create("instance"), mate = part.create("mate"),
                 shown = part.create("view"), list = part.create("table");
  for (EntityId id : {a, b, mate}) part.set(id, "owner", Ref{all});
  part.set(a, "body", Ref{body}), part.set(b, "body", Ref{given});
  part.set(mate, "shapes", Shapes{{"face", a, "6/end", "", {}}, {"face", b, "20/1", "", {}}});
  for (EntityId id : {shown, list}) part.set(id, "owner", Ref{sheet});
  part.set(shown, "kind", std::string("assembly")), part.set(shown, "assembly", Ref{all});
  part.set(list, "source", std::string("assembly")), part.set(list, "of", Ref{all});
  part.commit();
  // Schema 9: a group, a dimension style and a font.
  rules.begin("schema 9");
  const EntityId style = rules.create("dim_style", "Architect"), font = rules.create("font", "Mine");
  rules.set(style, "dim_tip", std::string("tick"));
  const std::string fontFile = rules.addFile(aiocad::media::keepFile(std::string("\0\1\0\0", 4)));
  rules.set(style, "dim_font", fontFile);
  rules.set(font, "media", fontFile);
  rules.set(dia, "style", Ref{style});
  rules.set(rules.create("group", "Pair"), "members", Refs{line, ring, dia});
  rules.commit();
  int n = 0;
  for (const Document* d : {&empty, &full, &drawing, &planDoc, &rules, &part}) {
    const auto snap = d->snapshotForSave();
    const auto bytes = aiocad::io::serialize(snap);
    write(dir + "/load/seed" + std::to_string(n) + ".aiocad", std::string(bytes.begin(), bytes.end()));
    write(dir + "/json/seed" + std::to_string(n) + ".json", aiocad::io::documentJson(snap));
    ++n;
  }
  return 0;
}
