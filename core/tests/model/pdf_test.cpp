// SPDX-License-Identifier: GPL-3.0-or-later
// PDF export at scale (M3 step 12): the sheet layout, the page content, and the scale checked
// on a rendered page (poppler's pdftoppm, where installed, as in CI).
#include <gtest/gtest.h>
#include <miniz.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "document/document.h"
#include "error.h"
#include "io/pdf.h"

using namespace aiocad;
using geom2d::Box2;

namespace {

std::string out(const std::string& name) { return std::string(AIOCAD_TEST_OUTPUT_DIR) + "/" + name; }

#if defined(_WIN32)
bool have(const char*) { return false; }  // the external checks run on Linux (and macOS)
std::string run(const std::string&) { return {}; }
#else
bool have(const char* tool) {
  const std::string cmd = std::string(tool) + " -v > /dev/null 2>&1";
  return std::system(cmd.c_str()) == 0 || std::system((std::string(tool) + " --version > /dev/null 2>&1").c_str()) == 0;
}

std::string run(const std::string& cmd) {
  std::string s;
  FILE* p = popen(cmd.c_str(), "r");
  if (!p) return s;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, p)) > 0) s.append(buf, n);
  pclose(p);
  return s;
}
#endif

// The page's content stream, inflated.
std::string content(const std::vector<uint8_t>& pdf) {
  const std::string s(pdf.begin(), pdf.end());
  const size_t a = s.find("stream\n") + 7, b = s.find("\nendstream");
  std::vector<unsigned char> buf(64 << 20);
  mz_ulong len = mz_ulong(buf.size());
  if (mz_uncompress(buf.data(), &len, reinterpret_cast<const unsigned char*>(s.data() + a), mz_ulong(b - a)) != MZ_OK) {
    return {};
  }
  return std::string(buf.begin(), buf.begin() + long(len));
}

std::unique_ptr<doc::Document> tenMetreLine(uint32_t colour = 0) {
  auto p = std::make_unique<doc::Document>();
  doc::Document& d = *p;
  d.begin("line");
  const doc::EntityId l = d.create("line", "");
  d.set(l, "start", doc::Point{0, 0});
  d.set(l, "end", doc::Point{10000, 0});
  if (colour) d.set(l, "colour", doc::Colour{colour});
  d.commit();
  return p;
}

// Reads a binary PGM (pdftoppm -gray).
struct Gray {
  int w = 0, h = 0;
  std::vector<uint8_t> px;
  uint8_t at(int x, int y) const { return px[size_t(y) * w + x]; }
};
Gray readPgm(const std::string& path) {
  Gray g;
  std::ifstream f(path, std::ios::binary);
  std::string magic;
  int maxv = 0;
  f >> magic >> g.w >> g.h >> maxv;
  f.get();
  g.px.resize(size_t(g.w) * g.h);
  f.read(reinterpret_cast<char*>(g.px.data()), std::streamsize(g.px.size()));
  return g;
}

}  // namespace

TEST(Pdf, LayoutOnA3AtOneToAHundred) {
  auto ten = tenMetreLine();
  doc::Document& d = *ten;
  io::PdfOptions o;  // A3 landscape, 1:100, 10 mm margins
  const io::PdfLayout l = io::pdfLayout(d, o);
  EXPECT_DOUBLE_EQ(l.width, 420);
  EXPECT_DOUBLE_EQ(l.height, 297);
  EXPECT_FALSE(l.empty);
  EXPECT_DOUBLE_EQ(l.scale, 100);
  EXPECT_NEAR(l.frame.min.x, 10, 1e-9);
  EXPECT_NEAR(l.frame.max.y, 287, 1e-9);
  EXPECT_TRUE(l.table.empty());  // no plan, no schedule
  // The model area is the drawing area x 100, centred on the line.
  EXPECT_NEAR((l.model.max.x - l.model.min.x) / (l.area.max.x - l.area.min.x), 100, 1e-9);
  EXPECT_NEAR((l.model.min.x + l.model.max.x) / 2, 5000, 1e-6);
  EXPECT_NEAR((l.model.min.y + l.model.max.y) / 2, 0, 1e-6);

  o.scale = 0;  // fit: the 10 m line fills the area's width
  const io::PdfLayout fit = io::pdfLayout(d, o);
  EXPECT_NEAR(10000 / fit.scale, fit.area.max.x - fit.area.min.x, 1e-6);

  o.paper = "B5";
  EXPECT_THROW(io::pdfLayout(d, o), Error);
  o.paper = "A4";
  o.scale = 0.5;
  EXPECT_THROW(io::pdfLayout(d, o), Error);
  o.scale = 100;
  o.margin = 200;
  EXPECT_THROW(io::pdfLayout(d, o), Error);
}

TEST(Pdf, TheFileIsValidAndTenMetresMeasureTenCentimetres) {
  auto ten = tenMetreLine();
  doc::Document& d = *ten;
  io::PdfOptions o;
  o.title = "Ten metres \xE2\x80\x94 test";  // an em dash: the title is UTF-16 in the file
  o.date = "2026-12-22";
  const std::string path = out("ten_metres.pdf");
  io::exportPdf(d, path, o);
  std::ifstream f(path, std::ios::binary);
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), {});
  ASSERT_GT(bytes.size(), 200u);
  const std::string s(bytes.begin(), bytes.end());
  EXPECT_EQ(s.rfind("%PDF-1.4", 0), 0u);
  EXPECT_NE(s.find("/MediaBox [0 0 1190.551 841.89]"), std::string::npos);
  EXPECT_NE(s.find("<FEFF00540065006E"), std::string::npos);  // "Ten"
  EXPECT_NE(s.find("2014"), std::string::npos);                // the em dash
  // The xref offsets point at their objects.
  const size_t xref = std::stoul(s.substr(s.rfind("startxref") + 10));
  EXPECT_EQ(s.compare(xref, 4, "xref"), 0);
  std::istringstream xs(s.substr(xref));
  std::string line;
  std::getline(xs, line);
  std::getline(xs, line);
  std::getline(xs, line);  // the free entry
  for (int i = 1; i <= 5; ++i) {
    std::getline(xs, line);
    const size_t off = std::stoul(line.substr(0, 10));
    EXPECT_EQ(s.compare(off, std::to_string(i).size() + 6, std::to_string(i) + " 0 obj"), 0) << i;
  }

  if (have("pdfinfo")) {
    const std::string info = run("pdfinfo '" + path + "' 2>&1");
    EXPECT_TRUE(std::regex_search(info, std::regex(R"(Pages:\s+1\n)"))) << info;
    EXPECT_NE(info.find("1190.55 x 841.89 pts"), std::string::npos) << info;
    EXPECT_EQ(info.find("Error"), std::string::npos) << info;
  }
  if (have("qpdf")) {
    const std::string check = run("qpdf --check '" + path + "' 2>&1");
    EXPECT_NE(check.find("No syntax or stream encoding errors"), std::string::npos) << check;
  }
  if (!have("pdftoppm")) GTEST_SKIP() << "pdftoppm not installed: the raster scale check needs poppler-utils";
  // At 254 dpi a pixel is 0.1 mm: the line's dark run is 1000 px (± 0.2 mm, and its round caps).
  const std::string stem = out("ten_metres");
  ASSERT_EQ(std::system(("pdftoppm -r 254 -gray -singlefile '" + path + "' '" + stem + "'").c_str()), 0);
  const Gray g = readPgm(stem + ".pgm");
  ASSERT_NEAR(g.w, 4200, 1);
  ASSERT_NEAR(g.h, 2970, 1);
  // The line is at the drawing area's centre height.
  const io::PdfLayout l = io::pdfLayout(d, o);
  const int y = int(std::lround((297 - (l.area.min.y + l.area.max.y) / 2) * 10));
  int first = -1, last = -1;
  for (int yy = y - 3; yy <= y + 3; ++yy) {
    for (int x = 0; x < g.w; ++x) {
      // Within the drawing area only (the frame is dark too).
      if (x < (l.area.min.x + 0.5) * 10 || x > (l.area.max.x - 0.5) * 10) continue;
      if (g.at(x, yy) < 128) {
        if (first < 0 || x < first) first = x;
        last = std::max(last, x);
      }
    }
  }
  ASSERT_GE(first, 0);
  const double caps = 0.25;  // the line's width: half of it beyond each end
  EXPECT_NEAR((last - first + 1) / 10.0, 100 + caps, 0.2 + 0.1);
}

TEST(Pdf, MonochromeByDefaultColoursOnRequest) {
  auto ten = tenMetreLine(0xC03030FF);
  doc::Document& d = *ten;
  io::PdfOptions o;
  std::string c = content(io::pdfBytes(d, o));
  ASSERT_FALSE(c.empty());
  // Every stroke colour is black and every fill a grey.
  std::smatch m;
  const std::regex rg(R"(([0-9.]+) ([0-9.]+) ([0-9.]+) (RG|rg))");
  for (auto it = std::sregex_iterator(c.begin(), c.end(), rg); it != std::sregex_iterator(); ++it) {
    EXPECT_EQ((*it)[1], (*it)[2]) << (*it)[0];
    EXPECT_EQ((*it)[2], (*it)[3]) << (*it)[0];
    if ((*it)[4] == "RG") EXPECT_EQ((*it)[1], "0");
  }
  o.monochrome = false;
  c = content(io::pdfBytes(d, o));
  EXPECT_NE(c.find("0.753 0.188 0.188 RG"), std::string::npos);
  // A white line prints black.
  auto white = tenMetreLine(0xFFFFFFFF);
  c = content(io::pdfBytes(*white, o));
  EXPECT_EQ(c.find("1 1 1 RG"), std::string::npos);
  // Line widths in mm (the page is in mm), never thinner than 0.13.
  EXPECT_NE(c.find(" 0.25 w"), std::string::npos);
  // A window clips: the drawing is inside the area's clipping rectangle.
  EXPECT_NE(c.find(" re W n"), std::string::npos);
}

TEST(Pdf, APickedWindowPrintsNothingAroundIt) {
  auto ten = tenMetreLine();
  io::PdfOptions o = io::pdfOptionsFromJson(R"({"scale":100,"window":[2000,-1000,6000,1000],"clip":true})");
  EXPECT_TRUE(o.clip);
  const io::PdfLayout l = io::pdfLayout(*ten, o);
  EXPECT_NEAR(l.clip.max.x - l.clip.min.x, 40, 1e-9);  // 4 m x 2 m at 1:100, in the middle
  EXPECT_NEAR(l.clip.max.y - l.clip.min.y, 20, 1e-9);
  EXPECT_NEAR(l.clip.centre().x, l.area.centre().x, 1e-9);
  const std::string c = content(io::pdfBytes(*ten, o));
  EXPECT_NE(c.find(" 40 20 re W n"), std::string::npos);
  // Bigger than the page: the page's area is the limit.
  o.window = Box2{{-1e6, -1e6}, {1e6, 1e6}};
  EXPECT_EQ(io::pdfLayout(*ten, o).clip.min, l.area.min);
  EXPECT_EQ(io::pdfLayout(*ten, o).clip.max, l.area.max);
  o.clip = false;
  o.window = Box2{{2000, -1000}, {6000, 1000}};
  EXPECT_EQ(io::pdfLayout(*ten, o).clip.max, l.area.max);
}

TEST(Pdf, PolylineWidthsPrint) {
  // A white polyline 500 mm wide: 5 mm of black at 1:100, whatever its line weight.
  doc::Document d;
  d.begin("wide");
  const doc::EntityId l = d.create("polyline");
  d.set(l, "vertices", doc::Points{{0, 0, 0}, {10000, 0, 0}});
  d.set(l, "width", 500.0);
  d.set(l, "colour", doc::Colour{0xFFFFFFFF});
  d.commit();
  io::PdfOptions o;
  o.scale = 100;
  std::string c = content(io::pdfBytes(d, o));
  ASSERT_FALSE(c.empty());
  EXPECT_NE(c.find("0 0 0 rg"), std::string::npos);
  if (have("pdftoppm")) {
    const std::string pdf = out("wide.pdf");
    const auto bytes = io::pdfBytes(d, o);
    std::ofstream(pdf, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    run("pdftoppm -r 254 -gray -singlefile '" + pdf + "' '" + out("wide") + "'");  // 10 px per mm
    const Gray g = readPgm(out("wide.pgm"));
    ASSERT_GT(g.w, 0);
    int best = 0;
    for (int x = 0; x < g.w; x += 50) {
      int dark = 0, run = 0;
      for (int y = 0; y < g.h; ++y) dark = std::max(dark, run = g.at(x, y) < 128 ? run + 1 : 0);
      if (dark > 45 && dark < 55) ++best;
    }
    EXPECT_GE(best, 18);  // 100 mm of it, looked at every 5 mm
  }
  // Dashed: only the dashes, no line through the gaps.
  d.begin("dashed");
  d.set(l, "linetype", std::string("dashed"));
  d.set(doc::kDocumentEntity, "ltscale", 100.0);
  d.commit();
  c = content(io::pdfBytes(d, o));
  EXPECT_NE(c.find("0 0 0 rg"), std::string::npos);
  EXPECT_EQ(c.find(" 0.13 w"), std::string::npos);
}

TEST(Pdf, APlanPrintsItsDrawingScheduleAndNorth) {
  doc::Document d;
  d.begin("plan");
  const doc::Point pts[] = {{0, 0}, {6000, 0}, {6000, 4000}, {0, 4000}};
  std::vector<doc::EntityId> walls;
  for (int i = 0; i < 4; ++i) {
    const doc::EntityId w = d.create("wall", "");
    d.set(w, "start", pts[i]);
    d.set(w, "end", pts[(i + 1) % 4]);
    walls.push_back(w);
  }
  const doc::EntityId door = d.create("opening", "");
  d.set(door, "wall", doc::Ref{walls[0]});
  d.set(door, "offset", 1500.0);
  const doc::EntityId room = d.create("room", "");
  d.rename(room, "Living");
  d.set(room, "label", doc::Point{3000, 2000});
  d.commit();
  io::PdfOptions o;
  o.title = "House";
  io::PdfLayout l;
  const std::vector<uint8_t> pdf = io::pdfBytes(d, o, &l);
  EXPECT_FALSE(l.empty);
  EXPECT_FALSE(l.table.empty());  // the room schedule
  EXPECT_LT(l.area.max.x, l.table.min.x);
  const std::string c = content(pdf);
  // Wall poché as grey fills, face lines 0.5 mm, the door swing dashed? no: solid, light.
  EXPECT_NE(c.find(" 0.5 w"), std::string::npos);
  EXPECT_NE(c.find(" rg\n"), std::string::npos);
  EXPECT_NE(c.find("f*"), std::string::npos);
  // The schedule can be left out.
  o.schedule = false;
  EXPECT_TRUE(io::pdfLayout(d, o).table.empty());
  o.schedule = true;
  o.date = "2026-12-22";
  const std::string path = out("plan.pdf");
  io::exportPdf(d, path, o);
  if (have("pdfinfo")) {
    EXPECT_TRUE(std::regex_search(run("pdfinfo '" + path + "' 2>&1"), std::regex(R"(Title:\s+House\n)")));
  }
}

TEST(Pdf, PreviewIsThePageAsAnImage) {
  auto ten = tenMetreLine();
  doc::Document& d = *ten;
  io::PdfOptions o;
  o.paper = "A4";
  o.landscape = false;
  io::PdfLayout l;
  const std::vector<uint8_t> png = io::pdfPreviewPng(d, o, 420, &l);
  ASSERT_GT(png.size(), 33u);
  EXPECT_EQ(std::string(png.begin() + 1, png.begin() + 4), "PNG");
  auto be32 = [&](size_t at) { return (uint32_t(png[at]) << 24) | (uint32_t(png[at + 1]) << 16) | (uint32_t(png[at + 2]) << 8) | png[at + 3]; };
  EXPECT_EQ(be32(16), 420u);
  EXPECT_EQ(be32(20), 594u);  // 297 / 210 x 420
  EXPECT_DOUBLE_EQ(l.width, 210);
  EXPECT_THROW(io::pdfPreviewPng(d, o, 10), Error);
  std::ofstream(out("preview_a4.png"), std::ios::binary).write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
}

// Where the first and last dark pixels of a row are; -1 without any.
std::pair<int, int> darkRun(const Gray& g, int y) {
  std::pair<int, int> out{-1, -1};
  for (int x = 0; x < g.w; ++x) {
    if (g.at(x, y) >= 128) continue;
    if (out.first < 0) out.first = x;
    out.second = x;
  }
  return out;
}

TEST(Pdf, SheetsArePagesTrueToScale) {
  auto ten = tenMetreLine();
  doc::Document& d = *ten;
  EXPECT_THROW(io::sheetsPdfBytes(d, nullptr, {}), Error);  // none yet
  d.begin("sheets");
  d.rename(doc::kDocumentEntity, "House");
  const auto sheet = [&](const char* name, const char* paper, bool landscape, double order) {
    const doc::EntityId id = d.create("sheet", name);
    d.set(id, "paper", std::string(paper));
    d.set(id, "landscape", landscape);
    d.set(id, "frame", false);
    d.set(id, "order", order);
    return id;
  };
  const doc::EntityId second = sheet("D\xC3\xA9tail", "A4", false, 2), first = sheet("Plan", "A3", true, 1);
  const doc::EntityId view = d.create("view");
  d.set(view, "owner", doc::Ref{first});
  d.set(view, "kind", std::string("model"));
  d.set(view, "position", doc::Point{200, 150});
  d.set(view, "target", doc::Point{5000, 0});
  d.set(view, "scale", 50.0);
  d.set(view, "width", 300.0);
  d.set(view, "height", 100.0);
  const doc::EntityId line = d.create("line");
  d.set(line, "owner", doc::Ref{second});
  d.set(line, "start", doc::Point{50, 100});
  d.set(line, "end", doc::Point{150, 100});
  d.set(line, "colour", doc::Colour{0xC00000FF});
  d.commit();

  std::vector<io::PdfPage> pages;
  const std::string path = out("sheets.pdf");
  pages = io::exportSheetsPdf(d, nullptr, path, {});
  ASSERT_EQ(pages.size(), 2u);
  EXPECT_EQ(pages[0].sheet, first);
  EXPECT_EQ(pages[1].name, "D\xC3\xA9tail");
  EXPECT_DOUBLE_EQ(pages[1].width, 210);
  std::ifstream f(path, std::ios::binary);
  const std::string s((std::istreambuf_iterator<char>(f)), {});
  EXPECT_NE(s.find("/MediaBox [0 0 1190.551 841.89]"), std::string::npos);
  EXPECT_NE(s.find("/MediaBox [0 0 595.276 841.89]"), std::string::npos);
  EXPECT_NE(s.find("<FEFF00440"), std::string::npos);
  // One of them, in black.
  io::PdfSheetOptions o = io::pdfSheetOptionsFromJson("{\"sheets\":[" + std::to_string(second) + "],\"monochrome\":true}");
  const std::string alone = content(io::sheetsPdfBytes(d, nullptr, o, &pages));
  ASSERT_EQ(pages.size(), 1u);
  EXPECT_NE(alone.find("0 0 0 RG"), std::string::npos);
  EXPECT_EQ(alone.find("0.753 0 0 RG"), std::string::npos);
  o.monochrome = false;
  EXPECT_NE(content(io::sheetsPdfBytes(d, nullptr, o)).find("0.753 0 0 RG"), std::string::npos);
  o.sheets = {line};
  EXPECT_THROW(io::sheetsPdfBytes(d, nullptr, o), Error);
  EXPECT_THROW(io::pdfSheetOptionsFromJson(R"({"sheets":["a"]})"), Error);

  if (have("qpdf")) {
    const std::string check = run("qpdf --check '" + path + "' 2>&1");
    EXPECT_NE(check.find("No syntax or stream encoding errors"), std::string::npos) << check;
  }
  if (!have("pdftoppm")) GTEST_SKIP() << "pdftoppm not installed: the raster scale check needs poppler-utils";
  EXPECT_TRUE(std::regex_search(run("pdfinfo '" + path + "' 2>&1"), std::regex(R"(Pages:\s+2\n)")));
  ASSERT_EQ(std::system(("pdftoppm -r 254 -gray '" + path + "' '" + out("sheets") + "'").c_str()), 0);
  // Ten metres at 1:50, and 100 mm of the sheet itself; a pixel is 0.1 mm.
  const auto one = darkRun(readPgm(out("sheets-1.pgm")), int(std::lround((297 - 150) * 10)));
  ASSERT_GE(one.first, 0);
  EXPECT_NEAR(one.first, 1000, 4);
  EXPECT_NEAR(one.second, 3000, 4);
  const auto two = darkRun(readPgm(out("sheets-2.pgm")), int(std::lround((297 - 100) * 10)));
  EXPECT_NEAR(two.first, 500, 4);
  EXPECT_NEAR(two.second, 1500, 4);
}

// How often `what` is in it.
size_t times(const std::string& s, const std::string& what) {
  size_t n = 0;
  for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + what.size())) ++n;
  return n;
}
void save(const std::string& name, const std::vector<uint8_t>& bytes) {
  std::ofstream(out(name), std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
}

TEST(Pdf, ALargeDrawingOnSeveralPages) {
  auto ten = tenMetreLine();
  io::PdfOptions o;
  o.paper = "A4";
  o.scale = 20;  // 500 mm of line; an A4 sheet across shows 269 of it
  o.tiles = true;
  const io::PdfLayout first = io::pdfLayout(*ten, o);
  EXPECT_EQ(first.cols, 2);
  EXPECT_EQ(first.rows, 1);
  o.page = 1;
  const io::PdfLayout second = io::pdfLayout(*ten, o);
  EXPECT_EQ(second.page, 1);
  EXPECT_LE(first.model.min.x, 0);
  EXPECT_GE(second.model.max.x, 10000);
  EXPECT_NEAR(first.model.max.x - second.model.min.x, 10 * 20, 1e-6);  // both show 10 mm of paper
  const std::vector<uint8_t> pdf = io::pdfBytes(*ten, o);
  save("two_pages.pdf", pdf);
  EXPECT_EQ(times(std::string(pdf.begin(), pdf.end()), "/Type /Page "), 2u);
  o.format = "svg";
  EXPECT_THROW(io::pdfBytes(*ten, o), Error);
  o.format = "pdf";
  o.scale = 1;  // 38 pages across
  EXPECT_EQ(io::pdfLayout(*ten, o).cols, 39);
  ten->begin("up");
  const doc::EntityId up = ten->create("line", "");
  ten->set(up, "start", doc::Point{0, 0});
  ten->set(up, "end", doc::Point{0, 10000});
  ten->commit();
  EXPECT_THROW(io::pdfLayout(*ten, o), Error);  // too many
  o.scale = 20;
  const io::PdfLayout grid = io::pdfLayout(*ten, o);
  EXPECT_EQ(grid.cols, 2);
  EXPECT_EQ(grid.rows, 4);
  o.page = 0;
  EXPECT_GT(io::pdfLayout(*ten, o).model.min.y, io::pdfLayout(*ten, [&] { auto p = o; p.page = 7; return p; }()).model.min.y);  // from the top
}

TEST(Pdf, PaperAsLargeAsTheDrawing) {
  auto ten = tenMetreLine(0x2060FFFF);
  io::PdfOptions o;
  o.paper = "drawing";
  o.margin = 5;
  o.scale = 50;
  const io::PdfLayout l = io::pdfLayout(*ten, o);
  EXPECT_DOUBLE_EQ(l.width, 210);
  EXPECT_DOUBLE_EQ(l.height, 11);
  EXPECT_TRUE(l.frame.empty());
  o.scale = 0;
  EXPECT_THROW(io::pdfLayout(*ten, o), Error);
  o.scale = 1;
  EXPECT_THROW(io::pdfLayout(*ten, o), Error);  // ten metres of paper

  // SVG: millimetres, the line 5 to 205 mm along, in its colour.
  o.scale = 50;
  o.format = "svg";
  o.monochrome = false;
  o.title = "Ten <metres> & more";
  const std::vector<uint8_t> bytes = io::pdfBytes(*ten, o);
  save("ten.svg", bytes);
  const std::string svg(bytes.begin(), bytes.end());
  EXPECT_NE(svg.find("width=\"210mm\" height=\"11mm\" viewBox=\"0 0 210 11\""), std::string::npos);
  EXPECT_NE(svg.find("Ten &lt;metres&gt; &amp; more"), std::string::npos);
  EXPECT_NE(svg.find("M5 5.5L205 5.5"), std::string::npos) << svg;
  EXPECT_NE(svg.find("stroke=\"#2060FF\""), std::string::npos);

  // PNG: as many pixels as asked for, and it says how large it is.
  o.format = "png";
  o.dpi = 254;  // ten pixels a millimetre
  const std::vector<uint8_t> png = io::pdfBytes(*ten, o);
  save("ten.png", png);
  const auto be32 = [&](size_t at) { return uint32_t(png[at]) << 24 | uint32_t(png[at + 1]) << 16 | uint32_t(png[at + 2]) << 8 | png[at + 3]; };
  EXPECT_EQ(be32(16), 2100u);
  EXPECT_EQ(be32(20), 110u);
  EXPECT_EQ(std::string(png.begin() + 37, png.begin() + 41), "pHYs");
  EXPECT_EQ(be32(41), 10000u);
  o.dpi = 2400;
  o.paper = "A0";
  EXPECT_THROW(io::pdfBytes(*ten, o), Error);  // billions of pixels
}

TEST(Pdf, OptionsFromJson) {
  const io::PdfOptions o = io::pdfOptionsFromJson(
      R"({"paper":"A1","landscape":false,"margin":15,"scale":50,"window":[1000,2000,0,0],"centre":false,
          "monochrome":false,"title":"T","date":"D","schedule":false,"tiles":true,"format":"png","dpi":96})");
  EXPECT_EQ(o.paper, "A1");
  EXPECT_FALSE(o.landscape);
  EXPECT_DOUBLE_EQ(o.margin, 15);
  EXPECT_DOUBLE_EQ(o.scale, 50);
  ASSERT_TRUE(o.window);
  EXPECT_DOUBLE_EQ(o.window->min.x, 0);
  EXPECT_DOUBLE_EQ(o.window->max.y, 2000);
  EXPECT_FALSE(o.centre);
  EXPECT_FALSE(o.monochrome);
  EXPECT_EQ(o.title, "T");
  EXPECT_FALSE(o.schedule);
  EXPECT_TRUE(o.tiles);
  EXPECT_EQ(o.format, "png");
  EXPECT_DOUBLE_EQ(o.dpi, 96);
  EXPECT_THROW(io::pdfOptionsFromJson(R"({"format":"gif"})"), Error);
  EXPECT_EQ(io::pdfOptionsFromJson("").paper, "A3");
  EXPECT_THROW(io::pdfOptionsFromJson("[1]"), Error);
  EXPECT_THROW(io::pdfOptionsFromJson(R"({"scale":"big"})"), Error);
  EXPECT_THROW(io::pdfOptionsFromJson(R"({"window":[0,0,0,5]})"), Error);
  EXPECT_THROW(io::pdfOptionsFromJson("{"), Error);
  const std::string j = io::pdfLayoutJson(io::pdfLayout(*tenMetreLine(), {}));
  EXPECT_NE(j.find("\"scale\":100"), std::string::npos) << j;
  EXPECT_NE(j.find("\"table\":null"), std::string::npos) << j;
}
