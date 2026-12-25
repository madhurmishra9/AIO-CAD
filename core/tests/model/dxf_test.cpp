// SPDX-License-Identifier: GPL-3.0-or-later
// DXF import and export (ADR-016) against the corpus in tests/fixtures/dxf (tools/gen_dxf_corpus.py).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "document/document.h"
#include "document/schema.h"
#include "draw2d/dimension.h"
#include "draw2d/drawing.h"
#include "draw2d/fill.h"
#include "draw2d/patterns.h"
#include "error.h"
#include "io/aiocad_file.h"
#include "io/atomic_file.h"
#include "io/dxf.h"
#include "io/dxf_common.h"
#include "io/dxf_tokens.h"

using namespace aiocad;
using namespace aiocad::doc;
namespace fs = std::filesystem;

namespace {

const std::string kDir = std::string(AIOCAD_FIXTURES_DIR) + "/dxf/";

bool inModelSpace(const Entity& e) {
  auto it = e.props.find("owner");
  return it == e.props.end() || std::get<Ref>(it->second).id == kNoEntity;
}

// Entities by type, in model space (and the non-drawing ones: layers, blocks...).
std::map<std::string, size_t> countTypes(const Document& d) {
  std::map<std::string, size_t> n;
  for (const auto& e : d.snapshot()) {
    if (inModelSpace(e)) n[e.type]++;
  }
  return n;
}

std::vector<Entity> ofType(const Document& d, const std::string& type) {
  std::vector<Entity> out;
  for (const auto& e : d.snapshot()) {
    if (e.type == type && inModelSpace(e)) out.push_back(e);
  }
  return out;
}

const Entity* named(const std::vector<Entity>& es, const std::string& name) {
  for (const auto& e : es) {
    if (e.name == name) return &e;
  }
  return nullptr;
}

template <class T>
const T& p(const Entity& e, const char* k) {
  return std::get<T>(e.props.at(k));
}

std::string tmpPath(const std::string& name) { return std::string(AIOCAD_TEST_OUTPUT_DIR) + "/" + name; }

}  // namespace

TEST(Dxf, Tokenizer) {
  const std::string s = "0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\nAC1027\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n"
                        "0\nLINE\n5\n2A\n8\n0\n10\n1.5\n 20\n2\n0\nENDSEC\n0\nEOF\n";
  const auto t = io::dxf::tokenize(s);
  EXPECT_EQ(t.version, "AC1027");
  ASSERT_EQ(t.records.size(), 1u);
  EXPECT_EQ(t.records[0].type, "LINE");
  EXPECT_EQ(t.records[0].handle, 0x2Au);
  ASSERT_EQ(t.records[0].groups.size(), 4u);
  EXPECT_EQ(t.records[0].groups[3].code, 20);
  EXPECT_EQ(t.records[0].groups[3].value, "2");
  // serialize and parse are inverses, including line breaks in values.
  std::vector<io::dxf::Group> g{{1, "a\nb"}, {10, "1"}};
  EXPECT_EQ(io::dxf::parse(io::dxf::serialize(g))[0].value, "a^Jb");
  EXPECT_THROW(io::dxf::tokenize(""), Error);
  EXPECT_THROW(io::dxf::tokenize("0\nSECTION\n2"), Error);
}

TEST(Dxf, ImportR2013) {
  const auto r = io::importDxfFile(kDir + "full_r2013.dxf");
  const Document& d = *r.document;
  const auto n = countTypes(d);
  std::printf("%s\n", r.report.toJson().c_str());
  for (const auto& [k, v] : n) std::printf("  %s: %zu\n", k.c_str(), v);
  EXPECT_EQ(r.report.version, "AC1027");

  // Layers: colour, visibility, lock, line type, weight.
  const auto layers = ofType(d, "layer");
  const Entity* walls = named(layers, "Walls");
  ASSERT_TRUE(walls);
  EXPECT_EQ(p<Colour>(*walls, "colour").rgba, 0xFF0000FFu);
  EXPECT_EQ(p<std::string>(*walls, "linetype"), "dashed");
  EXPECT_EQ(p<int64_t>(*walls, "lineweight"), 50);
  EXPECT_FALSE(p<bool>(*named(layers, "Hidden"), "visible"));
  EXPECT_FALSE(p<bool>(*named(layers, "Frozen"), "visible"));
  EXPECT_TRUE(p<bool>(*named(layers, "Locked"), "locked"));
  EXPECT_EQ(p<Colour>(*named(layers, "TrueColour"), "colour").rgba, 0x0AC81EFFu);

  // Geometry.
  EXPECT_EQ(n.at("line"), 3u);
  EXPECT_EQ(n.at("circle"), 2u);
  EXPECT_EQ(n.at("arc"), 1u);
  EXPECT_EQ(n.at("ellipse"), 2u);
  EXPECT_EQ(n.at("spline"), 3u);
  EXPECT_EQ(n.at("polyline"), 3u);
  EXPECT_EQ(n.at("point"), 1u);
  EXPECT_EQ(n.at("dimension"), 8u);
  EXPECT_EQ(n.at("insert"), 1u);
  // Door and ezdxf's arrow blocks; converted dimensions don't need their *D blocks.
  const auto blocks = ofType(d, "block");
  ASSERT_TRUE(named(blocks, "Door"));
  size_t dimBlocks = 0;
  for (const auto& b : blocks) dimBlocks += b.name.substr(0, 2) == "*D";
  EXPECT_EQ(dimBlocks, 0u);
  const auto arcs = ofType(d, "arc");
  EXPECT_NEAR(p<double>(arcs[0], "start_angle"), 10, 1e-9);
  EXPECT_NEAR(p<double>(arcs[0], "end_angle"), 80, 1e-9);
  const auto circles = ofType(d, "circle");
  bool trueColour = false;
  for (const auto& c : circles) trueColour = trueColour || p<Colour>(c, "colour").rgba == 0x112233FFu;
  EXPECT_TRUE(trueColour);

  // Text: TEXT, MTEXT, special characters, attribute values.
  const auto texts = ofType(d, "text");
  std::map<std::string, const Entity*> byText;
  for (const auto& t : texts) byText[p<std::string>(t, "text")] = &t;
  ASSERT_TRUE(byText.count("Left"));
  ASSERT_TRUE(byText.count("Centre"));
  EXPECT_EQ(p<std::string>(*byText["Centre"], "halign"), "center");
  EXPECT_EQ(p<std::string>(*byText["Centre"], "valign"), "middle");
  EXPECT_NEAR(p<double>(*byText["Centre"], "rotation"), 30, 1e-9);
  EXPECT_TRUE(byText.count("Diameter \xE2\x8C\x80" "10 \xC2\xB0 \xC2\xB1"));
  ASSERT_TRUE(byText.count("First line\nSecond bold line"));
  EXPECT_TRUE(p<bool>(*byText["First line\nSecond bold line"], "multiline"));
  EXPECT_TRUE(byText.count("D-01"));  // the attribute

  // Kept verbatim, and left out.
  EXPECT_EQ(r.report.kept.at("HATCH"), 2u);  // a gradient and a spline edge
  EXPECT_GE(r.report.kept.at("SOLID"), 1u);  // and in arrow blocks
  EXPECT_EQ(r.report.kept.at("LEADER"), 1u);
  EXPECT_EQ(r.report.kept.at("XLINE"), 1u);
  EXPECT_EQ(r.report.kept.at("RAY"), 1u);
  EXPECT_EQ(r.report.kept.at("3DFACE"), 1u);
  EXPECT_FALSE(r.report.kept.count("DIMENSION"));
  EXPECT_FALSE(r.report.kept.count("ATTDEF"));  // a field of its block
  EXPECT_EQ(r.report.kept.at("IMAGE"), 1u);  // with its IMAGEDEF, in OBJECTS
  EXPECT_EQ(r.report.kept.at("paper space (layouts)"), 1u);
  EXPECT_TRUE(r.report.leftOut.empty());
  // Paper space is a block, *Paper_Space, holding the layout's entities.
  const Entity* paper = named(blocks, "*Paper_Space");
  ASSERT_TRUE(paper);
  size_t inPaper = 0;
  for (const auto& e : d.snapshot()) {
    auto o = e.props.find("owner");
    if (o != e.props.end() && std::get<doc::Ref>(o->second).id == paper->id) ++inPaper;
  }
  EXPECT_EQ(inPaper, 1u);
  // The image's definition and the layouts are kept, with their references.
  std::map<std::string, size_t> objects;
  for (const auto& e : ofType(d, "dxf_raw")) {
    if (p<std::string>(e, "section") == "OBJECTS") objects[p<std::string>(e, "record")]++;
  }
  EXPECT_EQ(objects["IMAGEDEF"], 1u);
  EXPECT_EQ(objects["LAYOUT"], 2u);
  EXPECT_EQ(objects["SORTENTSTABLE"], 0u);
  bool borderline = false;
  for (const auto& e : ofType(d, "dxf_raw")) borderline = borderline || e.name == "BORDERLINE";
  EXPECT_TRUE(borderline);
}

double hatchArea(const Entity& e) {
  double a = 0;
  for (const auto& p : draw2d::fillPolygons(draw2d::hatchLoops(e, 0.001))) a += draw2d::area(p);
  return a;
}

std::optional<Entity> hatchAt(const Document& d, double x) {
  for (const auto& e : ofType(d, "hatch")) {
    if (std::fabs(std::get<Points>(e.props.at("vertices")).front().x - x) < 1e-6) return e;
  }
  return std::nullopt;
}

TEST(Dxf, Hatches) {
  for (const char* version : {"", "AC1027", "AC1015"}) {
    SCOPED_TRACE(version);
    auto r = io::importDxfFile(kDir + "full_r2013.dxf");
    if (*version) {  // through an export
      const std::string path = tmpPath(std::string("hatches_") + version + ".dxf");
      io::exportDxf(*r.document, path, version);
      r = io::importDxfFile(path);
    }
    const Document& d = *r.document;
    // Solid, from a polyline path.
    const std::optional<Entity> solid = hatchAt(d, 0);
    ASSERT_TRUE(solid);
    EXPECT_EQ(p<std::string>(*solid, "pattern"), "SOLID");
    EXPECT_NEAR(hatchArea(*solid), 100 * 100, 1e-6);
    // ANSI31 with a half-round end and a round hole: its own lines, in world units.
    const std::optional<Entity> pat = hatchAt(d, 300);
    ASSERT_TRUE(pat);
    EXPECT_EQ(p<std::string>(*pat, "pattern"), "ANSI31");
    EXPECT_NEAR(p<double>(*pat, "scale"), 10, 1e-9);
    EXPECT_EQ(p<Numbers>(*pat, "loops").size(), 2u);
    const auto fams = draw2d::parsePatternLines(p<Numbers>(*pat, "pattern_lines"));
    ASSERT_EQ(fams.size(), 1u);
    EXPECT_NEAR(fams[0].angle, 45, 1e-9);
    EXPECT_NEAR(std::hypot(fams[0].offset.x, fams[0].offset.y), 31.75, 1e-6);  // 3.175 at scale 10
    const double pi = std::acos(-1.0);
    EXPECT_NEAR(hatchArea(*pat), 100 * 100 + pi * 50 * 50 / 2 - pi * 20 * 20, 1);
    // The clockwise arc edge bulges up: a half disc above y = 1200.
    const std::optional<Entity> half = hatchAt(d, 600);
    ASSERT_TRUE(half);
    EXPECT_NEAR(hatchArea(*half), pi * 50 * 50 / 2, 0.5);
    double top = 0;
    for (const auto& s : draw2d::hatchLoops(*half, 0.01)) {
      for (const auto& q : s) top = std::max(top, q.y);
    }
    EXPECT_NEAR(top, 1250, 0.1);
    // The gradient and the spline-edged hatch stay raw.
    size_t raw = 0;
    for (const auto& e : ofType(d, "dxf_raw")) raw += p<std::string>(e, "record") == "HATCH";
    EXPECT_EQ(raw, *version && std::string(version) == "AC1015" ? 0u : 2u);
  }
}

TEST(Dxf, NamedPatternsExportTheirLines) {
  // A library pattern has no lines of its own: the export writes the pattern's, placed.
  Document d;
  d.begin("hatch");
  const EntityId h = d.create("hatch", "");
  d.set(h, "pattern", std::string("BRICK"));
  d.set(h, "scale", 2.0);
  d.set(h, "angle", 30.0);
  d.commit();
  const std::string path = tmpPath("named_pattern.dxf");
  io::exportDxf(d, path, "AC1027");
  const auto r = io::importDxfFile(path);
  const auto hs = ofType(*r.document, "hatch");
  ASSERT_EQ(hs.size(), 1u);
  EXPECT_EQ(p<std::string>(hs[0], "pattern"), "BRICK");
  const auto got = draw2d::parsePatternLines(p<Numbers>(hs[0], "pattern_lines"));
  const auto want = draw2d::placed(draw2d::hatchPattern("brick")->families, 2, 30);
  ASSERT_EQ(got.size(), want.size());
  for (size_t i = 0; i < got.size(); ++i) {
    EXPECT_NEAR(got[i].angle, want[i].angle, 1e-9);
    EXPECT_NEAR(got[i].offset.x, want[i].offset.x, 1e-9);
    EXPECT_NEAR(got[i].offset.y, want[i].offset.y, 1e-9);
    ASSERT_EQ(got[i].dashes.size(), want[i].dashes.size());
  }
}

TEST(Dxf, MirroredHatch) {
  // An extrusion of (0, 0, -1) mirrors x: the hatch lands at x = -10 .. 0, arcs turned over.
  const std::string dxf =
      "0\nSECTION\n2\nENTITIES\n0\nHATCH\n5\n2A\n8\n0\n100\nAcDbEntity\n100\nAcDbHatch\n10\n0\n20\n0\n30\n0\n"
      "210\n0\n220\n0\n230\n-1\n2\nSOLID\n70\n1\n71\n0\n91\n1\n92\n3\n72\n1\n73\n1\n93\n2\n"
      "10\n0\n20\n0\n42\n1\n10\n10\n20\n0\n42\n0\n97\n0\n75\n0\n76\n1\n98\n0\n0\nENDSEC\n0\nEOF\n";
  const auto r = io::importDxf(dxf);
  const auto hs = ofType(*r.document, "hatch");
  ASSERT_EQ(hs.size(), 1u);
  double lo = 1e9, hi = -1e9, ylo = 1e9;
  for (const auto& s : draw2d::hatchLoops(hs[0], 0.01)) {
    for (const auto& q : s) {
      lo = std::min(lo, q.x);
      hi = std::max(hi, q.x);
      ylo = std::min(ylo, q.y);
    }
  }
  EXPECT_NEAR(lo, -10, 1e-6);
  EXPECT_NEAR(hi, 0, 1e-6);
  EXPECT_NEAR(ylo, -5, 0.01);  // bulge 1 from (0,0) to (10,0) in OCS: the half circle below
  EXPECT_NEAR(hatchArea(hs[0]), std::acos(-1.0) * 25 / 2, 0.05);
}

// Found by fuzzing: alignments that don't exist are read as the default, left on the baseline.
TEST(Dxf, UnknownTextAlignments) {
  const auto text = [](const char* h, const char* v) {
    return std::string("0\nTEXT\n8\n0\n10\n1\n20\n2\n30\n0\n40\n5\n1\nabc\n72\n") + h + "\n11\n7\n21\n8\n31\n0\n73\n" + v + "\n";
  };
  const std::string s = "0\nSECTION\n2\nENTITIES\n" + text("-32766", "-32766") + text("6", "4") + text("1", "9") +
                        text("2", "3") + "0\nENDSEC\n0\nEOF\n";
  const auto r = io::importDxf(s);
  const auto texts = ofType(*r.document, "text");
  ASSERT_EQ(texts.size(), 4u);
  const char* expected[][2] = {{"left", "baseline"}, {"left", "baseline"}, {"center", "baseline"}, {"right", "top"}};
  for (size_t i = 0; i < 4; ++i) {
    EXPECT_EQ(p<std::string>(texts[i], "halign"), expected[i][0]) << i;
    EXPECT_EQ(p<std::string>(texts[i], "valign"), expected[i][1]) << i;
    // Default text is placed at its first point, any other at its second.
    EXPECT_NEAR(p<Point>(texts[i], "position").x, i < 2 ? 1 : 7, 1e-9) << i;
  }
}

TEST(Dxf, BinaryMatchesAscii) {
  const auto a = io::importDxfFile(kDir + "full_r2013.dxf");
  const auto b = io::importDxfFile(kDir + "full_r2013_binary.dxf");
  EXPECT_EQ(countTypes(*a.document), countTypes(*b.document));
  EXPECT_EQ(a.report.kept, b.report.kept);
}

TEST(Dxf, InchesAndCodePage) {
  const auto r = io::importDxfFile(kDir + "inches_r2000_cp1252.dxf");
  const Document& d = *r.document;
  EXPECT_EQ(p<std::string>(*d.get(kDocumentEntity), "units"), "in");
  bool cafe = false;
  for (const auto& t : ofType(d, "text")) cafe = cafe || p<std::string>(t, "text") == "Caf\xC3\xA9 cr\xC3\xA8me";
  EXPECT_TRUE(cafe);
  // Lengths are millimetres in the document.
  const auto lines = ofType(d, "line");
  ASSERT_FALSE(lines.empty());
  EXPECT_NEAR(p<Point>(lines[0], "end").x, 100 * 25.4, 1e-9);
}

// A hatch whose group 72 comes without the group 92 before it is damaged, and libdxfrw refuses the file. It read a
// member it had never set on the way (third_party/patches/libdxfrw); the fuzz build replays this file and stops there.
TEST(Dxf, HatchWithoutPathType) {
  try {
    io::importDxfFile(kDir + "hatch_without_path_type.dxf");
    FAIL() << "read a damaged hatch";
  } catch (const Error& e) {
    EXPECT_NE(std::string(e.what()).find("not a readable DXF file"), std::string::npos) << e.what();
  }
}

TEST(Dxf, ImportR12) {
  const auto r = io::importDxfFile(kDir + "basic_r12.dxf");
  const auto n = countTypes(*r.document);
  EXPECT_EQ(r.report.version, "AC1009");
  EXPECT_EQ(n.at("line"), 3u);
  EXPECT_EQ(n.at("polyline"), 1u);
  EXPECT_EQ(n.at("insert"), 1u);
  EXPECT_GE(r.report.kept.at("SOLID"), 1u);
}

TEST(Dxf, RoundTrip) {
  for (const char* version : {"AC1027", "AC1015", "AC1009"}) {
    SCOPED_TRACE(version);
    const auto a = io::importDxfFile(kDir + (std::string(version) == "AC1009" ? "basic_r12.dxf" : "full_r2013.dxf"));
    const std::string path = tmpPath(std::string("roundtrip_") + version + ".dxf");
    const auto rep = io::exportDxf(*a.document, path, version);
    std::printf("export %s: %s\n", version, rep.toJson().c_str());
    const auto b = io::importDxfFile(path);
    auto na = countTypes(*a.document), nb = countTypes(*b.document);
    // Only the CLASS records written records need are written; the styles of our fonts are new.
    for (auto* n : {&na, &nb}) {
      const Document& x = n == &na ? *a.document : *b.document;
      for (const auto& e : ofType(x, "dxf_raw")) {
        if (p<std::string>(e, "section") == "CLASSES" || e.name.starts_with("AIO ")) (*n)["dxf_raw"]--;
      }
    }
    if (std::string(version) == "AC1015") {
      // R2013 data is kept only for R2013 (or later) export.
      na.erase("dxf_raw");
      nb.erase("dxf_raw");
    }
    EXPECT_EQ(na, nb);
  }
}

TEST(Dxf, RejectsGarbage) {
  EXPECT_THROW(io::importDxf("hello"), Error);
  EXPECT_THROW(io::importDxf(std::string(100, '\0')), Error);
  EXPECT_THROW(io::exportDxf(Document(), tmpPath("x.dxf"), "AC1099"), Error);
}

TEST(Dxf, NonAsciiPaths) {
  // UTF-8 folder and file names (on Windows the export goes through an ASCII temporary folder).
  const std::string dir = tmpPath("pl\xC3\xA4ne \xD0\xBF\xD0\xBB\xD0\xB0\xD0\xBD");
  std::filesystem::create_directories(std::filesystem::path(std::u8string(dir.begin(), dir.end())));
  const std::string path = dir + "/k\xC3\xBC" "che.dxf";
  const auto src = io::importDxfFile(kDir + "basic_r12.dxf");
  const auto rep = io::exportDxf(*src.document, path, "AC1015");
  EXPECT_EQ(rep.converted, src.report.converted);
  const auto again = io::importDxfFile(path);
  EXPECT_EQ(again.report.converted, src.report.converted);
  std::filesystem::remove_all(std::filesystem::path(std::u8string(dir.begin(), dir.end())));
}


// ---- DXF content preserved in full (M3)

namespace {

struct Written {
  io::dxf::Tokens tokens;
  std::map<uint32_t, const io::dxf::Record*> byHandle;
  std::vector<std::string> dangling;  // "TYPE code value"
  size_t duplicates = 0;
  std::vector<const io::dxf::Record*> of(const std::string& type) const {
    std::vector<const io::dxf::Record*> out;
    for (const auto& r : tokens.records) {
      if (r.type == type) out.push_back(&r);
    }
    return out;
  }
  const io::dxf::Record* at(const std::string& value) const {
    auto it = byHandle.find(io::dxf::parseHandle(io::dxf::trimmed(value)));
    return it == byHandle.end() ? nullptr : it->second;
  }
  // The records a record's groups with this code point to.
  std::vector<const io::dxf::Record*> refs(const io::dxf::Record& r, int code) const {
    std::vector<const io::dxf::Record*> out;
    for (const auto& g : r.groups) {
      if (g.code == code) {
        if (auto* t = at(g.value)) out.push_back(t);
      }
    }
    return out;
  }
};

// An exported file's records, checked: unique handles, every reference to a record in the file.
Written readWritten(const std::string& path) {
  Written w;
  const std::vector<uint8_t> bytes = io::readFile(path, 1u << 30);
  w.tokens = io::dxf::tokenize(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
  std::set<uint32_t> handles;
  for (const auto& r : w.tokens.records) {
    bool own = true;  // the next code 5 is a (sub)record's own handle
    for (const auto& g : r.groups) {
      if (g.code == 0) own = true;
      if (own && (g.code == 5 || (g.code == 105 && r.type == "DIMSTYLE"))) {
        own = false;
        const uint32_t h = io::dxf::parseHandle(io::dxf::trimmed(g.value));
        if (!handles.insert(h).second) ++w.duplicates;
      }
    }
    if (r.handle) w.byHandle.emplace(r.handle, &r);
  }
  for (const auto& r : w.tokens.records) {
    for (const auto& g : r.groups) {
      if (io::dxf::valueType(g.code) != io::dxf::ValueType::Handle) continue;
      if (r.type == "DIMSTYLE" && g.code == 105) continue;
      const std::string v = io::dxf::trimmed(g.value);
      if (v != "0" && !handles.count(io::dxf::parseHandle(v))) {
        w.dangling.push_back(r.type + " " + std::to_string(g.code) + " " + v);
      }
    }
  }
  return w;
}

// A record's content without handles, references and (for entities) the layer.
std::string content(const io::dxf::Record& r) {
  std::string s = r.type;
  for (const auto& g : r.groups) {
    // Application groups go when nothing in them is written (a reactor on a group, say).
    if (g.code == 5 || g.code == 8 || g.code == 102 || io::dxf::valueType(g.code) == io::dxf::ValueType::Handle) {
      continue;
    }
    s += "|" + std::to_string(g.code) + "=" + g.value;
  }
  return s;
}

std::string valueOf(const io::dxf::Record& r, int code) {
  for (const auto& g : r.groups) {
    if (g.code == code) return io::dxf::trimmed(g.value);
  }
  return {};
}

}  // namespace

TEST(Dxf, FullContent) {
  const std::string src = kDir + "floorplan_r2013.dxf";
  auto a = io::importDxfFile(src);
  std::printf("import: %s\n", a.report.toJson().c_str());
  Document& d = *a.document;
  EXPECT_TRUE(a.report.leftOut.empty());
  for (const char* t : {"IMAGE", "WIPEOUT", "MLINE", "MULTILEADER"}) EXPECT_EQ(a.report.kept.at(t), 1u) << t;
  EXPECT_EQ(a.report.kept.at("paper space (layouts)"), 4u);  // 2 viewports and 2 texts

  // Edit: rename a layer and change a dimension.
  EntityId wall = 0, dim = 0;
  for (const auto& e : d.snapshot()) {
    if (e.type == "layer" && e.name == "A-WALL") wall = e.id;
    if (e.type == "dimension") dim = e.id;
  }
  ASSERT_TRUE(wall && dim);
  d.begin("edit");
  d.rename(wall, "Walls (new)");
  d.set(dim, "text", std::string("6 m"));
  d.commit();

  const std::string out = tmpPath("floorplan_AC1027.dxf");
  const auto rep = io::exportDxf(d, out, "AC1027");
  std::printf("export: %s\n", rep.toJson().c_str());
  EXPECT_TRUE(rep.leftOut.empty());
  EXPECT_TRUE(rep.notes.empty());
  const Written w = readWritten(out);
  EXPECT_EQ(w.duplicates, 0u);
  for (const auto& x : w.dangling) ADD_FAILURE() << "dangling reference: " << x;

  // Every kept record is written with its content.
  std::set<std::string> keptHandles;
  for (const auto& e : d.snapshot()) {
    if (e.type == "dxf_raw") keptHandles.insert(p<std::string>(e, "handle"));
  }
  const Written source = readWritten(src);
  std::multiset<std::string> before, after;
  std::map<std::string, size_t> keptTypes;
  for (const auto& r : source.tokens.records) {
    if (r.section != "OBJECTS" && r.section != "ENTITIES" && r.section != "BLOCKS") continue;
    if (!r.handle || !keptHandles.count(io::dxf::hexHandle(r.handle))) continue;
    if (r.type == "GROUP" || (r.type == "DICTIONARY" && valueOf(r, 330) == "0")) continue;  // libdxfrw writes these
    before.insert(content(r));
    keptTypes[r.type]++;
  }
  for (const auto& r : w.tokens.records) {
    if (keptTypes.count(r.type)) after.insert(content(r));
  }
  for (const auto& c : before) {
    if (!after.count(c)) ADD_FAILURE() << "not written as it was: " << c.substr(0, 200);
  }
  for (const char* t : {"LAYOUT", "IMAGEDEF", "IMAGEDEF_REACTOR", "MLINESTYLE", "MLEADERSTYLE", "XRECORD", "VIEWPORT"}) {
    EXPECT_GE(keptTypes[t], 1u) << t;
  }

  // References: layouts and their blocks, the image, styles, frozen layers, the group, XDATA.
  std::map<std::string, std::string> layoutBlock;  // a LAYOUT's name is its last 1, its block its second 330
  for (const auto* l : w.of("LAYOUT")) {
    std::string name;
    for (const auto& g : l->groups) {
      if (g.code == 1) name = g.value;
    }
    const auto br = w.refs(*l, 330);
    layoutBlock[name] = br.size() < 2 ? "" : br[1]->name;
  }
  EXPECT_EQ(layoutBlock["Model"], "*Model_Space");
  EXPECT_TRUE(io::dxf::iequals(layoutBlock["Layout1"], "*Paper_Space"));
  EXPECT_EQ(layoutBlock.size(), 4u);
  std::set<std::string> layoutBlocks;
  for (const auto& [k, v] : layoutBlock) layoutBlocks.insert(v);
  EXPECT_EQ(layoutBlocks.size(), 4u);
  ASSERT_EQ(w.of("IMAGE").size(), 1u);
  ASSERT_EQ(w.refs(*w.of("IMAGE")[0], 340).size(), 1u);
  EXPECT_EQ(w.refs(*w.of("IMAGE")[0], 340)[0]->type, "IMAGEDEF");
  EXPECT_EQ(w.refs(*w.of("MLINE")[0], 340)[0]->type, "MLINESTYLE");
  bool mleaderStyle = false;
  for (const auto* t : w.refs(*w.of("MULTILEADER")[0], 340)) mleaderStyle = mleaderStyle || t->type == "MLEADERSTYLE";
  EXPECT_TRUE(mleaderStyle);
  // The multileader's leader line type (ByBlock).
  bool leaderType = false;
  for (const auto* t : w.refs(*w.of("MULTILEADER")[0], 341)) leaderType = leaderType || t->type == "LTYPE";
  EXPECT_TRUE(leaderType);
  // The multiline's extension dictionary and its XRECORD.
  const auto xdict = w.refs(*w.of("MLINE")[0], 360);
  ASSERT_EQ(xdict.size(), 1u);
  const auto notes = w.refs(*xdict[0], 360).empty() ? w.refs(*xdict[0], 350) : w.refs(*xdict[0], 360);
  ASSERT_EQ(notes.size(), 1u);
  EXPECT_EQ(valueOf(*notes[0], 1), "kept with the multiline");
  // The group, with a converted line and a kept wipeout.
  ASSERT_EQ(w.of("GROUP").size(), 1u);
  std::set<std::string> members;
  for (const auto* m : w.refs(*w.of("GROUP")[0], 340)) members.insert(m->type);
  EXPECT_EQ(members, (std::set<std::string>{"LINE", "WIPEOUT"}));
  // Each member names the group among its reactors, as the group names it.
  const io::dxf::Record& group = *w.of("GROUP")[0];
  for (const auto* m : w.refs(group, 340)) {
    bool reactor = false, inReactors = false;
    for (const auto& g : m->groups) {
      if (g.code == 102) inReactors = io::dxf::trimmed(g.value) == "{ACAD_REACTORS";
      if (inReactors && g.code == 330) reactor = reactor || io::dxf::parseHandle(io::dxf::trimmed(g.value)) == group.handle;
    }
    EXPECT_TRUE(reactor) << m->type << " doesn't name its group as a reactor";
  }
  EXPECT_EQ(valueOf(*w.of("WIPEOUT")[0], 1001), "AIO_TEST");
  bool app = false, style = false;
  for (const auto* r : w.of("APPID")) app = app || r->name == "AIO_TEST";
  for (const auto* r : w.of("STYLE")) style = style || r->name == "ROOMS";
  EXPECT_TRUE(app);
  EXPECT_TRUE(style);
  // The edits.
  bool renamed = false;
  for (const auto* r : w.of("LAYER")) renamed = renamed || r->name == "Walls (new)";
  EXPECT_TRUE(renamed);
  EXPECT_EQ(valueOf(*w.of("MLINE")[0], 8), "Walls (new)");

  // And again: the same content.
  const auto b = io::importDxfFile(out);
  auto ka = a.report.kept, kb = b.report.kept;
  EXPECT_EQ(ka, kb);
  const std::string again = tmpPath("floorplan_AC1027_again.dxf");
  io::exportDxf(*b.document, again, "AC1027");
  const Written w2 = readWritten(again);
  EXPECT_TRUE(w2.dangling.empty());
  std::map<std::string, size_t> n1, n2;
  for (const auto& r : w.tokens.records) n1[r.section + "/" + r.type]++;
  for (const auto& r : w2.tokens.records) n2[r.section + "/" + r.type]++;
  EXPECT_EQ(n1, n2);
}

// A third-party R2018 file with tables (ezdxf's test data, MIT): kept with their styles and
// blocks, and written back in R2018 with every reference resolved.
TEST(Dxf, ThirdPartyTables) {
  const std::string src = kDir + "ezdxf_acad_table_r2018.dxf";
  const auto a = io::importDxfFile(src);
  std::printf("import: %s\n", a.report.toJson().c_str());
  EXPECT_EQ(a.report.version, "AC1032");
  EXPECT_EQ(a.report.kept.at("ACAD_TABLE"), 1u);
  const std::string out = tmpPath("tables_AC1032.dxf");
  const auto rep = io::exportDxf(*a.document, out, "AC1032");
  std::printf("export: %s\n", rep.toJson().c_str());
  EXPECT_TRUE(rep.leftOut.empty());
  const Written w = readWritten(out);
  EXPECT_EQ(w.duplicates, 0u);
  for (const auto& x : w.dangling) ADD_FAILURE() << "dangling reference: " << x;
  const auto tables = w.of("ACAD_TABLE");
  ASSERT_EQ(tables.size(), 1u);
  for (const auto* t : tables) {
    const auto style = w.refs(*t, 342);
    ASSERT_EQ(style.size(), 1u);
    EXPECT_EQ(style[0]->type, "TABLESTYLE");
    const auto block = w.refs(*t, 343);
    ASSERT_EQ(block.size(), 1u);
    EXPECT_EQ(block[0]->type, "BLOCK_RECORD");
    EXPECT_EQ(block[0]->name.substr(0, 2), "*T");
  }
  // An older version can't hold the R2018 records: they are reported, not written.
  const auto old = io::exportDxf(*a.document, tmpPath("tables_AC1027.dxf"), "AC1027");
  EXPECT_EQ(old.leftOut.at("ACAD_TABLE"), 1u);
  bool noted = false;
  for (const auto& n : old.notes) noted = noted || n.find("supporting records") != std::string::npos;
  EXPECT_TRUE(noted) << old.toJson();
  EXPECT_TRUE(readWritten(tmpPath("tables_AC1027.dxf")).dangling.empty());
}

// Constraints can't go into a DXF: the solved geometry does, and the report says what stayed.
TEST(Dxf, ConstraintsStayBehindAndAreReported) {
  const auto d = io::loadFile(std::string(AIOCAD_FIXTURES_DIR) + "/draft/constraints.aiocad");
  const size_t rules = d->list("constraint").size();
  size_t driving = 0;
  for (EntityId id : d->list("dimension")) driving += std::get<bool>(d->get(id)->props.at("driving"));
  ASSERT_GT(rules, 10u);
  ASSERT_GT(driving, 5u);
  const std::string out = tmpPath("constraints.dxf");
  const auto rep = io::exportDxf(*d, out, "AC1027");
  ASSERT_EQ(rep.notes.size(), 2u) << rep.toJson();
  EXPECT_EQ(rep.notes[0].find(std::to_string(rules) + " constraints weren't written"), 0u) << rep.notes[0];
  EXPECT_EQ(rep.notes[1].find(std::to_string(driving) + " driving dimensions were"), 0u) << rep.notes[1];
  EXPECT_EQ(io::exportDwg(*d, tmpPath("constraints.dwg"), "AC1027").notes.size(), 3u);  // and "experimental"
  const auto back = io::importDxfFile(out);
  for (const char* type : {"line", "arc", "circle", "dimension"}) {
    EXPECT_EQ(back.document->list(type).size(), d->list(type).size()) << type;
  }
  EXPECT_TRUE(back.document->list("constraint").empty());
}

TEST(Dxf, DimensionStyles) {
  Document d;
  d.begin("drawing");
  d.set(kDocumentEntity, "units", std::string("m"));
  d.set(kDocumentEntity, "dim_suffix", std::string(" m"));
  const EntityId style = d.create("dim_style", "Architect");
  const EntityId clash = d.create("dim_style", "standard");
  for (const auto& [k, v] : std::map<std::string, Value>{{"dim_text_height", 180.0}, {"dim_arrow_size", 120.0},
                                                         {"dim_tip", std::string("tick")}, {"dim_precision", int64_t{1}},
                                                         {"dim_rounding", 50.0}, {"dim_factor", 2.0}, {"dim_suffix", std::string(" ca.")}}) {
    d.set(style, k, v);
  }
  d.set(clash, "dim_tip", std::string("tick"));
  d.set(clash, "dim_arrow_size", 9.0);
  for (EntityId s : {EntityId{0}, style, clash}) {
    const EntityId dim = d.create("dimension");
    d.set(dim, "points", Points{{0, 0, 0}, {4030, 0, 0}, {2000, 500, 0}});
    d.set(dim, "style", Ref{s});
  }
  d.commit();
  const auto check = [&](const Document& b, bool dwg) {
    const auto styles = ofType(b, "dim_style");
    std::map<std::string, Entity> byName;
    for (const Entity& s : styles) byName[s.name] = s;
    ASSERT_EQ(byName.count("Architect"), 1u);
    ASSERT_EQ(byName.count("Style standard"), 1u);
    const Entity made = *d.get(style);
    for (const auto& [k, v] : made.props) {
      const Value& now = byName.at("Architect").props.at(k);
      if (const double* x = std::get_if<double>(&v)) {
        EXPECT_NEAR(std::get<double>(now), *x, 1e-6) << k;
      } else {
        EXPECT_TRUE(now == v) << k << (std::holds_alternative<std::string>(now) ? ": " + std::get<std::string>(now) : "");
      }
    }
    const auto dims = ofType(b, "dimension");
    ASSERT_EQ(dims.size(), 3u);
    EXPECT_NEAR(std::get<Points>(dims[0].props.at("points"))[1].x, 4030, 1e-6);  // DWG was once read as mm
    EXPECT_EQ(std::get<std::string>(b.get(kDocumentEntity)->props.at("units")), "m");
    EXPECT_EQ(std::get<Ref>(dims[0].props.at("style")), Ref{});
    EXPECT_EQ(std::get<Ref>(dims[1].props.at("style")).id, byName.at("Architect").id);
    EXPECT_EQ(std::get<Ref>(dims[2].props.at("style")).id, byName.at("Style standard").id);
    const Entity settings = *b.get(kDocumentEntity);
    if (!dwg) EXPECT_EQ(std::get<std::string>(settings.props.at("dim_suffix")), " m");
    const draw2d::DimStyle usual = draw2d::DimStyle::of(&settings);
    const auto says = [&](const Entity& e) {
      return draw2d::dimensionText(e, draw2d::dimStyleOf(e, usual, [&](EntityId id) {
        for (const Entity& s : styles) {
          if (s.id == id) return &s;
        }
        return static_cast<const Entity*>(nullptr);
      }));
    };
    EXPECT_EQ(says(dims[1]), "8.1 ca.");
    if (!dwg) EXPECT_EQ(says(dims[0]), "4.03 m");
  };
  for (const char* version : {"AC1015", "AC1027", "AC1032"}) {
    SCOPED_TRACE(version);
    io::exportDxf(d, tmpPath("styles.dxf"), version);
    check(*io::importDxfFile(tmpPath("styles.dxf")).document, false);
    io::exportDwg(d, tmpPath("styles.dwg"), version);
    check(*io::importDwgFile(tmpPath("styles.dwg")).document, true);
  }
}

TEST(Dxf, Groups) {
  Document d;
  d.begin("drawing");
  std::vector<EntityId> ids;
  for (int i = 0; i < 6; ++i) {
    ids.push_back(d.create(i % 2 ? "circle" : "text"));
    if (i % 2) d.set(ids.back(), "radius", 10.0 + i);
  }
  const EntityId named = d.create("group", "Table and chairs"), plain = d.create("group", "Two");
  d.set(named, "members", Refs{ids[0], ids[1], ids[2]});
  d.set(plain, "members", Refs{ids[4], ids[5]});
  d.commit();
  for (const char* version : {"AC1015", "AC1027", "AC1032"}) {
    SCOPED_TRACE(version);
    const auto rep = io::exportDxf(d, tmpPath("groups.dxf"), version);
    EXPECT_TRUE(rep.leftOut.empty());
    const auto b = io::importDxfFile(tmpPath("groups.dxf"));
    const auto groups = ofType(*b.document, "group");
    ASSERT_EQ(groups.size(), 2u);
    for (const Entity& r : ofType(*b.document, "dxf_raw")) EXPECT_NE(std::get<std::string>(r.props.at("record")), "GROUP");
    for (const Entity& g : groups) {
      const Refs m = std::get<Refs>(g.props.at("members"));
      EXPECT_EQ(m.size(), g.name == "Two" ? 2u : 3u) << g.name;
      EXPECT_EQ(b.document->get(m[0])->type, "text");
      EXPECT_EQ(std::get<double>(b.document->get(m[1])->props.at("radius")), g.name == "Two" ? 15 : 11);
    }
  }
  EXPECT_EQ(io::exportDwg(d, tmpPath("groups.dwg"), "AC1027").leftOut.at("group"), 2u);
  EXPECT_TRUE(ofType(*io::importDwgFile(tmpPath("groups.dwg")).document, "group").empty());
}
