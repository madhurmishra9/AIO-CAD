// SPDX-License-Identifier: GPL-3.0-or-later
// Sheets in DXF files (ADR-022): each is a layout. CI also checks the files with ezdxf
// (tools/ci/audit_dxf.py) and LibreCAD.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "document/document.h"
#include "draw2d/annotate.h"
#include "io/atomic_file.h"
#include "io/dxf.h"
#include "io/dxf_common.h"
#include "io/dxf_tokens.h"
#include "sheet/part_view.h"

using namespace aiocad;
using namespace aiocad::doc;
using geom2d::Vec2;
using io::dxf::Record;
using sheet::PartLine;
using sheet::PartView;
using sheet::Target;

namespace {

std::string tmpPath(const std::string& name) { return std::string(AIOCAD_TEST_OUTPUT_DIR) + "/" + name; }

// A drawing with two sheets: a window onto it and a title block on the first; a part from two
// sides, one of them cut, with notes on the second.
struct Drawing {
  std::unique_ptr<Document> own = std::make_unique<Document>();
  Document& d = *own;
  EntityId hiddenLayer, plan, details, front, section, block;
  io::SheetExport with;

  EntityId make(const char* type, const std::map<std::string, Value>& props, const char* name = nullptr) {
    const EntityId id = d.create(type);
    for (const auto& [k, v] : props) d.set(id, k, v);
    if (name) d.rename(id, name);
    return id;
  }

  explicit Drawing(const char* units = "mm") {
    d.begin("all");
    d.set(kDocumentEntity, "units", std::string(units));
    hiddenLayer = make("layer", {}, "Services");
    make("line", {{"start", Point{0, 0}}, {"end", Point{10000, 0}}, {"linetype", std::string("dashed")}});
    make("circle", {{"centre", Point{5000, 0}}, {"radius", 500.0}, {"layer", Ref{hiddenLayer}}});
    make("dimension", {{"kind", std::string("aligned")}, {"points", Points{{0, 0, 0}, {10000, 0, 0}, {5000, 800, 0}}}});

    plan = make("sheet", {{"order", 1.0}, {"paper", std::string("A3")}}, "Ground floor");
    make("view", {{"owner", Ref{plan}}, {"kind", std::string("model")}, {"position", Point{200, 150}}, {"target", Point{5000, 0}},
                  {"scale", 50.0}, {"width", 300.0}, {"height", 100.0}, {"hidden", Refs{hiddenLayer}}, {"caption", true}}, "Plan");
    block = make("block", {}, "Title block");
    make("line", {{"owner", Ref{block}}, {"start", Point{0, 0}}, {"end", Point{180, 0}}});
    make("field", {{"owner", Ref{block}}, {"position", Point{5, 5}}, {"tag", std::string("TITLE")}, {"prompt", std::string("Title")},
                   {"text", std::string("{document} {sheet}")}, {"height", 5.0}, {"width", 60.0}});
    make("field", {{"owner", Ref{block}}, {"position", Point{100, 5}}, {"tag", std::string("DRAWN BY")}});
    make("insert", {{"owner", Ref{plan}}, {"block", Ref{block}}, {"position", Point{200, 20}},
                    {"fields", Strings{"DRAWN BY", "R\xC3\xA1m"}}});

    details = make("sheet", {{"order", 2.0}, {"paper", std::string("A4")}, {"landscape", false}}, "Part: 1/2");
    front = make("view", {{"owner", Ref{details}}, {"kind", std::string("part")}, {"position", Point{60, 200}}, {"scale", 2.0}});
    section = make("view", {{"owner", Ref{details}}, {"kind", std::string("part")}, {"position", Point{60, 100}}, {"scale", 2.0},
                            {"parent", Ref{front}}, {"cut", Points{{-5, 20, 0}, {65, 20, 0}}}, {"letter", std::string("A")}});
    const auto dim = [&](const char* kind, Points at, double rotation = 0) {
      return make("dimension", {{"owner", Ref{details}}, {"view", Ref{front}}, {"kind", std::string(kind)}, {"points", std::move(at)},
                                {"rotation", rotation}});
    };
    dim("linear", {{0, 0, 0}, {60, 0, 0}, {30, -20, 0}});
    dim("diameter", {{25, 20, 0}, {35, 20, 0}, {45, 30, 0}});
    dim("ordinate", {{0, 0, 0}, {30, 20, 0}, {30, 60, 0}});
    dim("ordinate", {{0, 0, 0}, {30, 20, 0}, {80, 20, 0}}, 90);
    make("leader", {{"owner", Ref{details}}, {"view", Ref{front}}, {"points", Points{{60, 40, 0}, {80, 55, 0}}}, {"text", std::string("R2")}});
    make("centre_mark", {{"owner", Ref{details}}, {"view", Ref{front}}, {"points", Points{{30, 20, 0}, {35, 20, 0}}}});
    make("table", {{"owner", Ref{details}}, {"position", Point{30, 60}}, {"columns", Numbers{10, 20}}, {"rows", Numbers{7, 7}},
                   {"cells", Strings{"No", "Name", "1", "A name too long for its cell"}}});
    d.commit();

    auto parts = std::make_shared<sheet::PartViews>();
    auto plate = std::make_shared<PartView>();
    const Vec2 c[4] = {{0, 0}, {60, 0}, {60, 40}, {0, 40}};
    for (int i = 0; i < 4; ++i) plate->lines.push_back({PartLine::Edge, false, geom2d::Line{c[i], c[(i + 1) % 4]}, {}, 0});
    plate->lines.push_back({PartLine::Edge, false, geom2d::Circle{{30, 20}, 5}, {}, 0});
    plate->lines.push_back({PartLine::Edge, true, geom2d::Line{{10, 0}, {10, 40}}, {}, 0});
    plate->bounds = {{0, 0}, {60, 40}};
    auto cut = std::make_shared<PartView>();
    const Vec2 k[4] = {{0, 0}, {60, 0}, {60, 8}, {0, 8}};
    for (int i = 0; i < 4; ++i) cut->lines.push_back({PartLine::Cut, false, geom2d::Line{k[i], k[(i + 1) % 4]}, {}, 0});
    cut->cuts.push_back({7, {{k[0], k[1], k[2], k[3], k[0]}}});
    cut->bounds = {{0, 0}, {60, 8}};
    parts->views = {{front, plate}, {section, cut}};
    with.parts = parts;
    with.title = "House";
  }
};

struct File {
  io::dxf::Tokens t;
  explicit File(const std::string& path) {
    const auto b = io::readFile(path, 100 << 20);
    t = io::dxf::tokenize({reinterpret_cast<const char*>(b.data()), b.size()});
  }
  std::vector<const Record*> of(const std::string& type) const {
    std::vector<const Record*> out;
    for (const auto& r : t.records) {
      if (r.type == type) out.push_back(&r);
    }
    return out;
  }
};
std::vector<std::string> all(const Record& r, int code) {
  std::vector<std::string> out;
  for (const auto& g : r.groups) {
    if (g.code == code) out.push_back(io::dxf::trimmed(g.value));
  }
  return out;
}
double number(const Record& r, int code, size_t which = 0) {
  const auto v = all(r, code);
  return which < v.size() ? std::strtod(v[which].c_str(), nullptr) : NAN;
}

}  // namespace

TEST(SheetDxf, EachIsALayout) {
  Drawing a;
  const std::string path = tmpPath("sheets_AC1027.dxf");
  const auto rep = io::exportDxf(a.d, path, "AC1027", a.with);
  EXPECT_TRUE(rep.leftOut.empty()) << rep.toJson();
  const File f(path);

  // Three layouts in the dictionary, and each block record names its own.
  std::map<std::string, const Record*> layouts;
  for (const Record* l : f.of("LAYOUT")) layouts[all(*l, 1).back()] = l;
  ASSERT_EQ(layouts.size(), 3u);
  ASSERT_TRUE(layouts.count("Model") && layouts.count("Ground floor") && layouts.count("Part- 1-2"));
  std::map<std::string, std::string> recordOf;  // layout handle -> block
  for (const Record* b : f.of("BLOCK_RECORD")) {
    for (const auto& h : all(*b, 340)) recordOf[h] = b->name;
  }
  EXPECT_EQ(recordOf[io::dxf::hexHandle(layouts["Model"]->handle)], "*Model_Space");
  EXPECT_EQ(recordOf[io::dxf::hexHandle(layouts["Ground floor"]->handle)], "*Paper_Space");
  EXPECT_EQ(recordOf[io::dxf::hexHandle(layouts["Part- 1-2"]->handle)], "*Paper_Space0");
  EXPECT_DOUBLE_EQ(number(*layouts["Ground floor"], 44), 420);
  EXPECT_DOUBLE_EQ(number(*layouts["Part- 1-2"], 45), 297);

  // The window: 300 x 100 of paper at 1:50, onto (5000, 0), without the hidden layer.
  const auto windows = f.of("VIEWPORT");
  ASSERT_EQ(windows.size(), 3u);  // the second sheet's paper, the first one's, and its window
  const Record& v = *windows[2];
  EXPECT_DOUBLE_EQ(number(v, 10), 200);
  EXPECT_DOUBLE_EQ(number(v, 40), 300);
  EXPECT_DOUBLE_EQ(number(v, 45), 5000);
  EXPECT_DOUBLE_EQ(number(v, 12), 5000);
  std::string services;
  for (const Record* l : f.of("LAYER")) {
    if (l->name == "Services") services = io::dxf::hexHandle(l->handle);
    EXPECT_EQ(number(*l, 62), 7) << l->name;  // black on paper, white on a dark screen
  }
  EXPECT_EQ(all(v, 331), std::vector<std::string>{services});

  // The part: 60 long at 1:2 is 30 on paper; its dimension says 60.
  const auto on = [&](const char* type, const char* block) {
    std::vector<const Record*> out;
    for (const Record* r : f.of(type)) {
      if (r->block == block) out.push_back(r);
    }
    return out;
  };
  const auto circles = on("CIRCLE", "*Paper_Space0");
  ASSERT_EQ(circles.size(), 1u);
  EXPECT_DOUBLE_EQ(number(*circles[0], 40), 2.5);
  EXPECT_DOUBLE_EQ(number(*circles[0], 10), 75);
  std::multiset<std::string> says;
  for (const Record* r : on("DIMENSION", "*Paper_Space0")) says.insert(all(*r, 1).front());
  EXPECT_EQ(says, (std::multiset<std::string>{"60", "\xC3\x98" "10", "30", "20"}));
  EXPECT_EQ(on("HATCH", "*Paper_Space0").size(), 4u);  // the cut, the leader's tip and the cut's arrows
  size_t squeezed = 0;
  for (const Record* r : on("TEXT", "*Paper_Space0")) squeezed += number(*r, 41) < 0.9;
  EXPECT_EQ(squeezed, 1u);

  // The title block's fields are attributes, filled in for this sheet.
  ASSERT_EQ(on("ATTDEF", "Title block").size(), 2u);
  const Record* insert = nullptr;
  for (const Record* r : f.of("INSERT")) {
    if (r->section == "ENTITIES" && !all(*r, 67).empty()) insert = r;
  }
  ASSERT_TRUE(insert);
  const auto texts = all(*insert, 1);
  EXPECT_NE(std::find(texts.begin(), texts.end(), "House Ground floor"), texts.end());
  EXPECT_NE(std::find(texts.begin(), texts.end(), "R\xC3\xA1m"), texts.end());
}

TEST(SheetDxf, PaperIsInMillimetresOrInches) {
  for (const auto& [units, paper, drawing] : {std::tuple{"m", 1.0, 0.001}, std::tuple{"ft-in", 1 / 25.4, 1 / 25.4}}) {
    SCOPED_TRACE(units);
    Drawing a(units);
    const std::string path = tmpPath(std::string("sheets_") + units + ".dxf");
    io::exportDxf(a.d, path, "AC1032", a.with);
    const File f(path);
    const auto windows = f.of("VIEWPORT");
    ASSERT_EQ(windows.size(), 3u);
    EXPECT_NEAR(number(*windows[2], 40), 300 * paper, 1e-9);
    EXPECT_NEAR(number(*windows[2], 45), 5000 * drawing, 1e-9);
    for (const Record* r : f.of("INSERT")) {  // the block is drawn in the drawing's units
      if (r->section == "ENTITIES") EXPECT_NEAR(number(*r, 41), paper / drawing, 1e-9);
    }
  }
}

TEST(SheetDxf, LayoutsOfAnImportedFileStay) {
  auto r = io::importDxfFile(std::string(AIOCAD_FIXTURES_DIR) + "/dxf/full_r2013.dxf");
  Document& d = *r.document;
  const std::string path = tmpPath("sheets_AC1027_kept.dxf");
  io::exportDxf(d, path, "AC1027");
  const size_t before = File(path).of("LAYOUT").size();
  ASSERT_GE(before, 2u);
  d.begin("sheet");
  d.create("sheet", "layout1");
  d.commit();
  io::exportDxf(d, path, "AC1027");
  const File f(path);
  EXPECT_EQ(f.of("LAYOUT").size(), before + 1);
  size_t dictionaries = 0;
  for (const Record* x : f.of("DICTIONARY")) {
    const auto names = all(*x, 3);
    if (std::find(names.begin(), names.end(), "Model") == names.end()) continue;
    ++dictionaries;
    EXPECT_EQ(names.size(), before + 1);
    EXPECT_NE(std::find(names.begin(), names.end(), "layout1 (2)"), names.end());
  }
  EXPECT_EQ(dictionaries, 1u);
}

TEST(SheetDxf, LeftOutWhereTheFormatHasNone) {
  Drawing a;
  EXPECT_EQ(io::exportDxf(a.d, tmpPath("sheets_AC1009.dxf"), "AC1009", a.with).leftOut.at("sheet"), 2u);
  const auto rep = io::exportDwg(a.d, tmpPath("sheets.dwg"), "AC1027");
  EXPECT_EQ(rep.leftOut.at("sheet"), 2u);
  EXPECT_EQ(rep.leftOut.size(), 1u) << rep.toJson();
}

// A block's fields are attributes in a DXF file, and fields again when it is read.
TEST(SheetDxf, FieldsAreAttributes) {
  Document d;
  d.begin("block");
  const EntityId block = d.create("block", "Tag");
  d.set(block, "base", Point{10, 0});
  const auto field = [&](const char* tag, const char* text, double x) {
    const EntityId f = d.create("field");
    d.set(f, "owner", Ref{block});
    d.set(f, "tag", std::string(tag));
    d.set(f, "text", std::string(text));
    d.set(f, "prompt", std::string("Which?"));
    d.set(f, "position", Point{x, 5});
    d.set(f, "halign", std::string("center"));
  };
  field("NO", "0", 20);
  field("ROOM", "Kitchen", 40);
  const EntityId in = d.create("insert");
  d.set(in, "block", Ref{block});
  d.set(in, "position", Point{1000, 500});
  d.set(in, "rotation", 30.0);
  d.set(in, "scale_x", 2.0);
  d.set(in, "scale_y", 2.0);
  d.set(in, "fields", Strings{"NO", "17"});
  d.commit();
  for (const char* version : {"AC1009", "AC1027"}) {
    SCOPED_TRACE(version);
    const std::string path = tmpPath(std::string("fields_") + version + ".dxf");
    EXPECT_TRUE(io::exportDxf(d, path, version).leftOut.empty());
    const auto r = io::importDxfFile(path);
    std::vector<Entity> fields, inserts;
    size_t texts = 0;
    for (const auto& e : r.document->snapshot()) {
      if (e.type == "field") fields.push_back(e);
      if (e.type == "insert") inserts.push_back(e);
      texts += e.type == "text";
    }
    ASSERT_EQ(fields.size(), 2u);
    EXPECT_EQ(std::get<std::string>(fields[1].props.at("prompt")), "Which?");
    EXPECT_EQ(std::get<std::string>(fields[1].props.at("text")), "Kitchen");
    ASSERT_EQ(inserts.size(), 1u);
    EXPECT_EQ(std::get<Strings>(inserts[0].props.at("fields")), (Strings{"NO", "17", "ROOM", "Kitchen"}));
    EXPECT_EQ(texts, 0u);
  }
  // DWG has their texts, where they are.
  io::exportDwg(d, tmpPath("fields.dwg"), "AC1027");
  const auto r = io::importDwgFile(tmpPath("fields.dwg"));
  std::set<std::string> says;
  for (const auto& e : r.document->snapshot()) {
    if (e.type == "text") says.insert(std::get<std::string>(e.props.at("text")));
  }
  EXPECT_EQ(says, (std::set<std::string>{"17", "Kitchen"}));
}
