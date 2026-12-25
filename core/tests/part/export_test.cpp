// SPDX-License-Identifier: GPL-3.0-or-later
// Solids for other programs, their sizes, and their picture for thumbnails.
#include <gtest/gtest.h>

#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>

#include <BRepCheck_Analyzer.hxx>
#include <BRep_Builder.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <TDF_LabelSequence.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopoDS_Compound.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>

#include "enclosure.h"
#include "geom/exchange.h"
#include "geom/mesh.h"
#include "io/shaded_image.h"
#include "part/export.h"
#include "part/measure.h"

using namespace aiocad;
using namespace aiocad::part;
using doc::Ref;

namespace {

uint32_t u32(const std::vector<uint8_t>& b, size_t at) {
  return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
}
// The volume inside an STL's triangles.
double volumeOfStl(const std::vector<uint8_t>& b) {
  double six = 0;
  for (size_t t = 0; t < u32(b, 80); ++t) {
    double p[9];
    for (int k = 0; k < 9; ++k) p[k] = std::bit_cast<float>(u32(b, 84 + t * 50 + 12 + size_t(k) * 4));
    six += p[0] * (p[4] * p[8] - p[5] * p[7]) - p[1] * (p[3] * p[8] - p[5] * p[6]) + p[2] * (p[3] * p[7] - p[4] * p[6]);
  }
  return six / 6;
}

ExportBody bodyOf(Solid s, std::string name, uint32_t rgba = 0x336699FF) {
  return {1, std::move(name), rgba, std::make_shared<Solid>(std::move(s))};
}

}  // namespace

TEST(Export, StlOfTheEnclosureIsClosed) {
  Enclosure e;
  const PartPtr p = e.now();
  const auto bodies = copies(exportBodies(e.d->snapshot(), *p));
  ASSERT_EQ(bodies.size(), 1u);
  size_t before = 0;
  for (const auto [deviation, angle] : {std::pair{0.2, 0.52}, {0.05, 0.26}, {0.01, 0.1}}) {
    const StlResult r = toStl(copies(bodies), deviation, angle);
    EXPECT_TRUE(r.closed) << deviation;
    EXPECT_GT(r.triangles, before) << deviation;  // finer
    before = r.triangles;
    ASSERT_EQ(r.bytes.size(), 84 + r.triangles * 50);
    EXPECT_EQ(u32(r.bytes, 80), r.triangles);
    EXPECT_NE(std::memcmp(r.bytes.data(), "solid", 5), 0);
    // The surface is at most `deviation` off, and only where it is round.
    EXPECT_NEAR(volumeOfStl(r.bytes), Enclosure::expected(2), 1500 * deviation) << deviation;
  }
  EXPECT_THROW(toStl(bodies, 0, 0.3), Error);
  Progress cancelled;
  cancelled.cancel();
  EXPECT_THROW(toStl(bodies, 0.05, 0.3, &cancelled), Error);
}

TEST(Export, StlWithGapsSaysSo) {
  // A shell of faces without its lid.
  const Solid box = raise(rect(0, 0, 10, 10), 0, 10, 1);
  TopoDS_Compound open;
  BRep_Builder make;
  make.MakeCompound(open);
  for (int i = 1; i < box.faces().Extent(); ++i) make.Add(open, box.faces()(i));
  EXPECT_FALSE(toStl({bodyOf(Solid(open, {}), "open")}, 0.1, 0.5).closed);
  EXPECT_TRUE(toStl({bodyOf(box, "box")}, 0.1, 0.5).closed);
  // Far from the origin, where STL's numbers are coarse.
  EXPECT_TRUE(toStl({bodyOf(raise({circle("1", 80000, 50000, 7)}, 9000, 10, 1), "away")}, 0.05, 0.3).closed);
}

TEST(Export, StepKeepsNamesAndColours) {
  Enclosure e;
  e.d->begin("name");
  e.d->rename(e.body, "Gehäuse 'A' 外\\1");
  e.d->set(e.body, "colour", doc::Colour{0xC04020FF});
  e.d->commit();
  auto bodies = copies(exportBodies(e.d->snapshot(), *e.now()));
  bodies.push_back(bodyOf(raise(rect(200, 0, 210, 10), 0, 10, 1), "Peg"));
  const std::string text = toStep(bodies, "Enclosure");
  EXPECT_EQ(text.rfind("ISO-10303-21;", 0), 0u);
  EXPECT_NE(text.find("'AIO-CAD'"), std::string::npos);
  for (char c : text) ASSERT_TRUE(c == '\n' || (c >= 32 && c < 127)) << "STEP files are ASCII";

  const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/enclosure.step";
  std::ofstream(path, std::ios::binary) << text;
  Handle(TDocStd_Document) back = new TDocStd_Document("BinXCAF");
  STEPCAFControl_Reader reader;
  reader.SetColorMode(Standard_True);
  reader.SetNameMode(Standard_True);
  ASSERT_EQ(reader.ReadFile(path.c_str()), IFSelect_RetDone);
  ASSERT_TRUE(reader.Transfer(back));
  const auto shapes = XCAFDoc_DocumentTool::ShapeTool(back->Main());
  const auto colours = XCAFDoc_DocumentTool::ColorTool(back->Main());
  TDF_LabelSequence free;
  shapes->GetFreeShapes(free);
  ASSERT_EQ(free.Length(), 2);
  const auto nameOf = [&](int i) {
    Handle(TDataStd_Name) n;
    if (!free(i).FindAttribute(TDataStd_Name::GetID(), n)) return std::string();
    std::string s(size_t(n->Get().LengthOfCString()) + 1, '\0');
    Standard_PCharacter raw = s.data();
    s.resize(size_t(n->Get().ToUTF8CString(raw)));
    return s;
  };
  EXPECT_EQ(nameOf(1), "Gehäuse 'A' 外\\1");
  EXPECT_EQ(nameOf(2), "Peg");
  const TopoDS_Shape shape = shapes->GetShape(free(1));
  EXPECT_TRUE(BRepCheck_Analyzer(shape).IsValid());
  EXPECT_NEAR(volumeOf(shape), Enclosure::expected(2), 1e-2);
  Quantity_Color c;
  ASSERT_TRUE(colours->GetColor(shape, XCAFDoc_ColorSurf, c) || colours->GetColor(free(1), XCAFDoc_ColorSurf, c));
  double r, g, b;
  c.Values(r, g, b, Quantity_TOC_sRGB);
  EXPECT_NEAR(r, 0xC0 / 255.0, 0.01);
  EXPECT_NEAR(g, 0x40 / 255.0, 0.01);
  EXPECT_NEAR(b, 0x20 / 255.0, 0.01);
}

TEST(Export, IgesComesBackAsItWas) {
  Enclosure e;
  e.d->begin("name");
  e.d->rename(e.body, "Gehäuse 外");
  e.d->set(e.body, "colour", doc::Colour{0xC04020FF});
  e.d->commit();
  auto bodies = copies(exportBodies(e.d->snapshot(), *e.now()));
  bodies.push_back(bodyOf(raise(rect(200, 0, 210, 10), 0, 10, 1), "Peg"));
  const std::string text = toIges(bodies);
  std::ofstream(std::string(AIOCAD_TEST_OUTPUT_DIR) + "/enclosure.igs", std::ios::binary) << text;
  for (char c : text) ASSERT_TRUE(c == '\n' || c == '\r' || (c >= 32 && c < 127)) << "IGES files are ASCII";
  const auto back = geom::readExchange(media::File{"a", {text.begin(), text.end()}}, true);
  ASSERT_EQ(back->solids.size(), 2u);
  EXPECT_EQ(back->loose, 0u);
  double most = 0, least = 1e9;
  for (const auto& s : back->solids) {
    ASSERT_FALSE(s.solid.IsNull());
    most = std::max(most, volumeOf(s.solid)), least = std::min(least, volumeOf(s.solid));
    EXPECT_TRUE(s.name == "Geh_use _" || s.name == "Peg") << s.name;
    EXPECT_EQ(s.rgba >> 8 & 0xF0F0F0, s.name == "Peg" ? 0x306090u : 0xC04020u) << std::hex << s.rgba;
  }
  EXPECT_NEAR(most, Enclosure::expected(2), 0.5);
  EXPECT_NEAR(least, 1000, 1e-3);
}

TEST(Export, OnlyWhatShowsOrWhatIsAsked) {
  Enclosure e;
  const PartPtr p = e.now();
  EXPECT_EQ(exportBodies(e.d->snapshot(), *p).size(), 1u);
  e.change(e.body, "visible", false);
  EXPECT_TRUE(exportBodies(e.d->snapshot(), *p).empty());
  EXPECT_EQ(exportBodies(e.d->snapshot(), *p, {e.body}).size(), 1u);
  EXPECT_TRUE(exportBodies(e.d->snapshot(), *p, {e.base}).empty());
}

TEST(Measure, FacesEdgesAndBodies) {
  Enclosure e;
  const PartPtr p = e.now();
  const auto face = [&](gp_Pnt at) { return e.at(TopAbs_FACE, at); };
  const auto edge = [&](gp_Pnt at) { return e.at(TopAbs_EDGE, at); };

  const Measurement front = measure(*p, {edge({60, 0, 0})});
  EXPECT_NEAR(*front.length, 108, 1e-9);  // between two corners of radius 6
  EXPECT_FALSE(front.radius || front.area || front.distance);
  const Measurement corner = measure(*p, {edge({6 - 6 / std::sqrt(2.0), 6 - 6 / std::sqrt(2.0), 0})});
  EXPECT_NEAR(*corner.radius, 6, 1e-9);
  EXPECT_NEAR(*corner.length, 3 * geom2d::kPi, 1e-9);
  EXPECT_NEAR(*measure(*p, {edge({60, 0, 0}), edge({60, 0, 40})}).length, 216, 1e-9);

  // The wall: 2 mm between its sides, which are parallel.
  const Measurement wall = measure(*p, {face({60, 0, 20}), face({60, 2, 20})});
  EXPECT_NEAR(*wall.distance, 2, 1e-9);
  EXPECT_NEAR(*wall.angle, 0, 1e-9);
  EXPECT_NEAR(wall.to[1] - wall.from[1], 2, 1e-9);
  EXPECT_FALSE(wall.axes);
  EXPECT_NEAR(*wall.area, 2 * 108 * 40 - 0.0 - 2 * 108 * 1 - 0, 1) << "the inside is 38 high";
  // Outside faces at a corner: 90 degrees, touching or not.
  EXPECT_NEAR(*measure(*p, {face({60, 0, 20}), face({0, 40, 20})}).angle, 90, 1e-9);
  EXPECT_NEAR(*measure(*p, {edge({60, 0, 0}), face({0, 40, 20})}).angle, 90, 1e-9);
  EXPECT_NEAR(*measure(*p, {edge({60, 0, 0}), edge({0, 40, 0})}).angle, 90, 1e-9);

  // From boss to boss, by their sides and by their top edges.
  EXPECT_NEAR(*measure(*p, {face({16, 12, 6}), face({104, 12, 6})}).axes, 96, 1e-9);
  const Measurement tops = measure(*p, {edge({12, 16, 12}), edge({108, 16, 12})});
  EXPECT_NEAR(*tops.axes, 96, 1e-9);
  EXPECT_NEAR(*tops.distance, 88, 1e-6);
  EXPECT_NEAR(*measure(*p, {face({16, 12, 6})}).radius, 4, 1e-9);

  const Measurement all = measure(*p, {{"body", e.body, "", "", {}}});
  EXPECT_NEAR(*all.volume, Enclosure::expected(2), 1e-3);
  EXPECT_NEAR((*all.size)[0], 120, 1e-6);
  EXPECT_NEAR((*all.size)[1], 80, 1e-6);
  EXPECT_NEAR((*all.size)[2], 40, 1e-6);
  EXPECT_NE(toJson(all).find("\"size\":["), std::string::npos);
  EXPECT_FALSE(all.mass);
  EXPECT_NEAR((*all.centre)[0], 60, 1e-6);  // the same on both sides
  EXPECT_NEAR((*all.centre)[1], 40, 1e-6);
  const Measurement heavy = measure(*p, {{"body", e.body, "", "", {}}}, {{e.body, 2700}});
  EXPECT_NEAR(*heavy.mass, Enclosure::expected(2) * 2.7e-6, 1e-8);
  EXPECT_NEAR((*heavy.centre)[2], (*all.centre)[2], 1e-9);

  EXPECT_THROW(measure(*p, {}), Error);
  EXPECT_THROW(measure(*p, {{"face", e.body, "999/end", "", {}}}), Error);
  EXPECT_THROW(measure(*p, {{"body", 999, "", "", {}}}), Error);
}

TEST(ShadedImage, ShowsTheSolid) {
  Enclosure e;
  const PartPtr p = e.now();
  const auto mesh = std::make_shared<const geom::Mesh>(geom::meshShape(p->bodies.at(e.body)->shape()));
  constexpr int n = 256;
  const auto rgb = io::shadedRgb({{mesh, 0x5B7DB1FF}}, n);
  ASSERT_EQ(rgb.size(), size_t(n) * n * 3);
  std::ofstream out(std::string(AIOCAD_TEST_OUTPUT_DIR) + "/shaded_enclosure.ppm", std::ios::binary);
  out << "P6\n" << n << " " << n << "\n255\n";
  out.write(reinterpret_cast<const char*>(rgb.data()), std::streamsize(rgb.size()));
  size_t blue = 0, white = 0;
  for (size_t i = 0; i < rgb.size(); i += 3) {
    blue += rgb[i + 2] > rgb[i] + 15;
    white += rgb[i] == 255 && rgb[i + 1] == 255 && rgb[i + 2] == 255;
  }
  EXPECT_GT(blue, size_t(n) * n / 4);
  EXPECT_GT(white, size_t(n) * n / 5);
  EXPECT_EQ(rgb[0], 255);  // a margin
  EXPECT_TRUE(io::shadedRgb({}, n).empty());
  EXPECT_THROW(io::shadedRgb({}, 4), Error);
}
