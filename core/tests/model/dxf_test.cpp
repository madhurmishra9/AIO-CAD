// SPDX-License-Identifier: GPL-3.0-or-later
// DXF import and export (ADR-016) against the corpus in tests/fixtures/dxf (tools/gen_dxf_corpus.py).
#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <map>
#include <string>

#include "document/document.h"
#include "document/schema.h"
#include "error.h"
#include "io/atomic_file.h"
#include "io/dxf.h"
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
  EXPECT_EQ(n.at("dimension"), 7u);  // the ordinate dimension is kept raw
  EXPECT_EQ(n.at("insert"), 1u);
  // Door and ezdxf's arrow blocks; converted dimensions don't need their *D blocks.
  const auto blocks = ofType(d, "block");
  ASSERT_TRUE(named(blocks, "Door"));
  size_t dimBlocks = 0;
  for (const auto& b : blocks) dimBlocks += b.name.substr(0, 2) == "*D";
  EXPECT_EQ(dimBlocks, 1u);  // the kept ordinate dimension's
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
  EXPECT_EQ(r.report.kept.at("HATCH"), 1u);
  EXPECT_GE(r.report.kept.at("SOLID"), 1u);  // and in arrow blocks
  EXPECT_EQ(r.report.kept.at("LEADER"), 1u);
  EXPECT_EQ(r.report.kept.at("XLINE"), 1u);
  EXPECT_EQ(r.report.kept.at("RAY"), 1u);
  EXPECT_EQ(r.report.kept.at("3DFACE"), 1u);
  EXPECT_EQ(r.report.kept.at("DIMENSION"), 1u);  // ordinate
  EXPECT_EQ(r.report.kept.at("ATTDEF"), 1u);
  EXPECT_EQ(r.report.leftOut.at("IMAGE"), 1u);
  EXPECT_EQ(r.report.leftOut.at("paper space (layouts)"), 1u);
  bool borderline = false;
  for (const auto& e : ofType(d, "dxf_raw")) borderline = borderline || e.name == "BORDERLINE";
  EXPECT_TRUE(borderline);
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
