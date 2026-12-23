// SPDX-License-Identifier: GPL-3.0-or-later
// DWG import and experimental export through libdxfrw's DWG reader and writer (ADR-005).
#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <vector>
#include <string>

#include "document/document.h"
#include "error.h"
#include "io/atomic_file.h"
#include "io/dxf.h"
#include "document/schema.h"
#include "io/dxf_common.h"
#include "io/dxf_tokens.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

const std::string kDir = std::string(AIOCAD_FIXTURES_DIR) + "/dxf/";
std::string tmpPath(const std::string& name) { return std::string(AIOCAD_TEST_OUTPUT_DIR) + "/" + name; }

bool inModelSpace(const Entity& e) {
  auto it = e.props.find("owner");
  return it == e.props.end() || std::get<Ref>(it->second).id == kNoEntity;
}

// Drawing entities by type, in model space, and the layers and blocks.
std::map<std::string, size_t> countTypes(const Document& d) {
  std::map<std::string, size_t> n;
  for (const auto& e : d.snapshot()) {
    if (e.type == "dxf_raw" || e.type == "dwg_raw" || e.type == "document") continue;
    // Anonymous blocks: a dimension's graphics, which DWG export writes only for the dimensions
    // it writes, and paper space layouts, which are checked on their own.
    if (e.type == "block" && !e.name.empty() && e.name[0] == '*') continue;
    if (inModelSpace(e)) n[e.type]++;
  }
  return n;
}

template <class T>
const T& p(const Entity& e, const char* k) {
  return std::get<T>(e.props.at(k));
}

std::optional<Entity> firstOf(const Document& d, const std::string& type) {
  for (const auto& e : d.snapshot()) {
    if (e.type == type && inModelSpace(e)) return e;
  }
  return std::nullopt;
}

// LibreDWG's dwg2dxf, an independent DWG reader (GPL-3.0-or-later; CI only, never shipped).
#if defined(_WIN32)
bool haveDwg2Dxf() { return false; }
#else
bool haveDwg2Dxf() { return std::system("dwg2dxf --version > /dev/null 2>&1") == 0; }
#endif

}  // namespace

// A DXF drawing written as DWG in every version libdxfrw writes, and read back: the same
// entities, layers and blocks, in the same places.
TEST(Dwg, RoundTripEveryVersion) {
  const auto a = io::importDxfFile(kDir + "full_r2013.dxf");
  const auto na = countTypes(*a.document);
  for (const char* version : {"AC1015", "AC1018", "AC1021", "AC1024", "AC1027", "AC1032"}) {
    SCOPED_TRACE(version);
    const std::string path = tmpPath(std::string("roundtrip_") + version + ".dwg");
    const auto rep = io::exportDwg(*a.document, path, version);
    std::printf("export %s: %s\n", version, rep.toJson().c_str());
    const auto bytes = io::readFile(path, io::kMaxDxfBytes);
    ASSERT_GT(bytes.size(), 1000u);
    EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 6), version);  // the file's magic
    const auto b = io::importDwgFile(path);
    std::printf("import %s: %s\n", version, b.report.toJson().c_str());
    EXPECT_EQ(b.report.version, version);
    EXPECT_EQ(na, countTypes(*b.document));
    // The paper space entity is still in paper space.
    size_t paper = 0;
    for (const auto& e : b.document->snapshot()) {
      if (e.type == "block" && e.name == "*Paper_Space") {
        for (const auto& x : b.document->snapshot()) {
          auto o = x.props.find("owner");
          paper += o != x.props.end() && std::get<Ref>(o->second).id == e.id;
        }
      }
    }
    EXPECT_EQ(paper, 1u);
    // A line keeps its ends.
    const auto la = firstOf(*a.document, "line");
    const auto lb = firstOf(*b.document, "line");
    ASSERT_TRUE(la && lb);
    EXPECT_NEAR(p<Point>(*la, "start").x, p<Point>(*lb, "start").x, 1e-6);
    EXPECT_NEAR(p<Point>(*la, "end").y, p<Point>(*lb, "end").y, 1e-6);
  }
}

// A third-party floor plan drawing.
TEST(Dwg, AFloorPlanDrawing) {
  const auto a = io::importDxfFile(kDir + "floorplan_r2013.dxf");
  const auto rep = io::exportDwg(*a.document, tmpPath("floorplan.dwg"), "AC1027");
  const auto b = io::importDwgFile(tmpPath("floorplan.dwg"));
  EXPECT_EQ(countTypes(*a.document), countTypes(*b.document));
}

TEST(Dwg, RejectsGarbageAndOtherVersions) {
  EXPECT_THROW(io::importDwg("hello"), Error);
  EXPECT_THROW(io::importDwg(std::string(4096, '\0')), Error);
  EXPECT_THROW(io::importDwg("AC1027" + std::string(4096, '\x55')), Error);
  EXPECT_THROW(io::exportDwg(Document(), tmpPath("x.dwg"), "AC1009"), Error);  // R12 DWG isn't written
  EXPECT_THROW(io::exportDwg(Document(), tmpPath("x.dwg"), "AC1099"), Error);
}

TEST(Dwg, AnEmptyDocument) {
  const auto rep = io::exportDwg(Document(), tmpPath("empty.dwg"), "AC1027");
  const auto b = io::importDwgFile(tmpPath("empty.dwg"));
  EXPECT_EQ(b.report.version, "AC1027");
  EXPECT_EQ(countTypes(*b.document), (std::map<std::string, size_t>{{"layer", 1}}));
}

// Every DWG written is read by LibreDWG (converted to DXF by its dwg2dxf), and holds the same
// drawing: LibreDWG finds the same entities in model and paper space as the document has.
TEST(Dwg, LibreDwgReadsTheSameDrawing) {
  if (!haveDwg2Dxf()) GTEST_SKIP() << "LibreDWG's dwg2dxf isn't installed (CI builds it)";
  const auto a = io::importDxfFile(kDir + "full_r2013.dxf");
  // What the DWG holds: the document's entities outside blocks (model and paper space).
  std::set<EntityId> paper;
  for (const auto& e : a.document->snapshot()) {
    if (e.type == "block" && e.name == "*Paper_Space") paper.insert(e.id);
  }
  std::map<std::string, size_t> expected;
  for (const auto& e : a.document->snapshot()) {
    const doc::TypeSpec* t = doc::findType(e.type);
    if (!t || !t->drawable2d || e.type == "dxf_raw") continue;
    auto o = e.props.find("owner");
    const EntityId owner = o == e.props.end() ? kNoEntity : std::get<Ref>(o->second).id;
    if (owner == kNoEntity || paper.count(owner)) expected[e.type]++;
  }
  static const std::map<std::string, std::string> kOurs{
      {"LINE", "line"},     {"CIRCLE", "circle"},       {"ARC", "arc"},       {"ELLIPSE", "ellipse"},
      {"SPLINE", "spline"}, {"LWPOLYLINE", "polyline"}, {"POLYLINE", "polyline"}, {"POINT", "point"},
      {"TEXT", "text"},     {"MTEXT", "text"},          {"INSERT", "insert"}, {"HATCH", "hatch"},
      {"DIMENSION", "dimension"}};
  for (const char* version : {"AC1015", "AC1018", "AC1021", "AC1024", "AC1027", "AC1032"}) {
    SCOPED_TRACE(version);
    const std::string dwg = tmpPath(std::string("libredwg_") + version + ".dwg");
    const std::string dxf = tmpPath(std::string("libredwg_") + version + ".dxf");
    io::exportDwg(*a.document, dwg, version);
    std::remove(dxf.c_str());
    const std::string cmd = "dwg2dxf -y -o '" + dxf + "' '" + dwg + "' > '" + dxf + ".log' 2>&1";
    ASSERT_EQ(std::system(cmd.c_str()), 0) << cmd;
    const auto bytes = io::readFile(dxf, io::kMaxDxfBytes);
    const auto tokens = io::dxf::tokenize(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    std::map<std::string, size_t> found;
    for (const auto& r : tokens.records) {
      if (r.section != "ENTITIES") continue;
      auto it = kOurs.find(r.type);
      found[it == kOurs.end() ? r.type : it->second]++;
    }
    EXPECT_EQ(found, expected);
  }
}

// Third-party DWG files (LibreDWG's test data in CI: AIOCAD_DWG_CORPUS names its folder). Every
// file opens or is refused with an Error; the job summary gets the coverage by version.
TEST(Dwg, Corpus) {
  const char* dir = std::getenv("AIOCAD_DWG_CORPUS");
  if (!dir || !*dir) GTEST_SKIP() << "set AIOCAD_DWG_CORPUS to a folder of DWG files";
  struct Count {
    size_t files = 0, opened = 0, entities = 0;
  };
  std::map<std::string, Count> byVersion;
  std::vector<std::string> refused;
  for (const auto& f : std::filesystem::recursive_directory_iterator(dir)) {
    if (!f.is_regular_file()) continue;
    std::string ext = f.path().extension().string();
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext != ".dwg") continue;
    const auto bytes = io::readFile(f.path().string(), io::kMaxDxfBytes);
    const std::string magic(bytes.begin(), bytes.begin() + std::min<size_t>(6, bytes.size()));
    Count& c = byVersion[magic.rfind("AC", 0) == 0 ? magic : "pre-R13"];
    ++c.files;
    try {
      const auto r = io::importDwg(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
      ++c.opened;
      c.entities += r.report.converted;
      // What was read is written again, and reads back.
      const std::string out = tmpPath("corpus.dwg");
      io::exportDwg(*r.document, out, "AC1027");
      (void)io::importDwgFile(out);
    } catch (const Error& e) {
      refused.push_back(f.path().filename().string() + " (" + magic + "): " + e.what());
    }
  }
  std::printf("[ corpus ] DWG files by version: opened / files (entities converted)\n");
  for (const auto& [v, c] : byVersion) {
    std::printf("[ corpus ] %s: %zu / %zu (%zu)\n", v.c_str(), c.opened, c.files, c.entities);
  }
  for (const auto& r : refused) std::printf("[ corpus ] refused: %s\n", r.c_str());
  EXPECT_FALSE(byVersion.empty());
}
