// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures (M6b): reading them, keeping them in the document and its file, and drawing them.
#include <gtest/gtest.h>
#include <miniz.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "document/document.h"
#include "draw2d/drawing.h"
#include "error.h"
#include "io/aiocad_file.h"
#include "io/dxf.h"
#include "io/pdf.h"
#include "media/picture.h"
#include "sheet/drawing.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

std::vector<uint8_t> file(const std::string& name) {
  std::ifstream in(std::string(AIOCAD_FIXTURES_DIR) + "/pictures/" + name, std::ios::binary);
  EXPECT_TRUE(in) << name;
  return {std::istreambuf_iterator<char>(in), {}};
}

bool fails(const std::function<void()>& f, ErrorKind kind = ErrorKind::Format) {
  try {
    f();
  } catch (const Error& e) {
    return e.kind() == kind;
  }
  return false;
}

// Which corner's colour a pixel has: r(ed), g(reen), b(lue), y(ellow), . (transparent), ?
char colourAt(const media::Pixels& p, int x, int y) {
  const uint8_t* c = &p.rgba[(size_t(y) * size_t(p.width) + size_t(x)) * 4];
  if (c[3] == 0) return '.';
  const bool r = c[0] > 150, g = c[1] > 130, b = c[2] > 150;
  return r && g && !b ? 'y' : r && !g && !b ? 'r' : g && !r && !b ? 'g' : b && !r && !g ? 'b' : '?';
}
std::string corners(const media::Pixels& p) {
  const int l = p.width / 4, r = p.width * 3 / 4, t = p.height / 4, b = p.height * 3 / 4;
  return {colourAt(p, l, t), colourAt(p, r, t), colourAt(p, l, b), colourAt(p, r, b)};
}

EntityId place(Document& d, const std::string& media, double x, double y, double w, double h, double turn = 0) {
  const EntityId id = d.create("image");
  d.set(id, "media", media);
  d.set(id, "position", Point{x, y});
  d.set(id, "width", w);
  d.set(id, "height", h);
  d.set(id, "rotation", turn);
  return id;
}

}  // namespace

TEST(Picture, Checksum) {
  EXPECT_EQ(media::sha256(nullptr, 0), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  const std::string abc = "abc", two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  EXPECT_EQ(media::sha256(reinterpret_cast<const uint8_t*>(abc.data()), 3), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  EXPECT_EQ(media::sha256(reinterpret_cast<const uint8_t*>(two.data()), two.size()),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST(Picture, PhotosAreTheRightWayUp) {
  for (int k = 1; k <= 8; ++k) {
    const auto p = media::readPicture(file("turned" + std::to_string(k) + ".jpg"));
    EXPECT_TRUE(p->jpeg);
    EXPECT_EQ(p->turn, k);
    EXPECT_EQ(p->components, 3);
    EXPECT_EQ(p->width, 48) << k;
    EXPECT_EQ(p->height, 32) << k;
    const media::Pixels px = media::decode(*p);
    EXPECT_EQ(px.width, 48);
    EXPECT_EQ(corners(px), "rgby") << k;
    EXPECT_EQ(corners(media::decode(*p, 20)), "rgby") << k;
  }
}

TEST(Picture, Kinds) {
  const auto png = media::readPicture(file("corners.png"));
  EXPECT_FALSE(png->jpeg);
  media::Pixels px = media::decode(*png);
  EXPECT_EQ(corners(px), "rgb.");
  media::multiplyAlpha(px);
  EXPECT_EQ(px.rgba[(31 * 48 + 47) * 4], 0);  // nothing left under a transparent pixel
  const media::Pixels less = media::decode(*png, 16);
  EXPECT_EQ(less.width, 16);
  EXPECT_EQ(less.height, 11);
  EXPECT_EQ(media::readPicture(file("grey.jpg"))->components, 1);
  const auto inks = media::readPicture(file("inks.jpg"));
  EXPECT_EQ(inks->components, 4);
  EXPECT_EQ(corners(media::decode(*inks)), "rgby");
}

TEST(Picture, RefusesWhatItCannotRead) {
  EXPECT_TRUE(fails([] { media::readPicture({}); }));
  EXPECT_TRUE(fails([] { media::readPicture({'G', 'I', 'F', '8', '9', 'a', 0, 0, 0, 0}); }));
  EXPECT_TRUE(fails([] { media::readPicture(std::vector<uint8_t>(media::kMaxPictureBytes + 1, 0xFF)); }));
  auto huge = file("corners.png");  // says 65535 × 65535
  huge[16] = huge[17] = huge[20] = huge[21] = 0;
  huge[18] = huge[19] = huge[22] = huge[23] = 0xFF;
  EXPECT_TRUE(fails([&] { media::readPicture(huge); }));
  auto cut = file("corners.png");
  cut.resize(cut.size() / 2);
  EXPECT_TRUE(fails([&] { media::decode(*media::readPicture(cut)); }));
}

TEST(Picture, SavedWithTheDocument) {
  Document d;
  const std::string used = d.addPicture(media::readPicture(file("turned6.jpg")));
  const std::string unused = d.addPicture(media::readPicture(file("grey.jpg")));
  EXPECT_EQ(d.addPicture(media::readPicture(file("turned6.jpg"))), used);  // once
  d.begin("place");
  const EntityId id = place(d, used, 0, 0, 480, 320);
  place(d, used, 1000, 0, 240, 160);
  place(d, std::string(64, 'a'), 2000, 0, 10, 10);  // a picture that isn't there
  d.commit();
  const auto bytes = io::serialize(d.snapshotForSave());
  mz_zip_archive zip{};
  ASSERT_TRUE(mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0));
  EXPECT_GE(mz_zip_reader_locate_file(&zip, ("media/" + used).c_str(), nullptr, 0), 0);
  EXPECT_LT(mz_zip_reader_locate_file(&zip, ("media/" + unused).c_str(), nullptr, 0), 0);
  mz_zip_reader_end(&zip);
  const auto back = io::deserialize(bytes.data(), bytes.size());
  ASSERT_TRUE(back->picture(used));
  EXPECT_EQ(back->picture(used)->bytes, file("turned6.jpg"));
  EXPECT_FALSE(back->picture(unused));
  EXPECT_FALSE(back->picture(std::string(64, 'a')));
  // One that no image shows any more is there again after undo.
  d.begin("remove");
  d.remove(id);
  d.commit();
  d.undo();
  EXPECT_TRUE(d.picture(used));
  EXPECT_EQ(d.snapshotForSave().pictures.size(), 1u);
}

// A damaged picture is left out; the drawing opens.
TEST(Picture, DamagedInTheFile) {
  Document d;
  const std::string id = d.addPicture(media::readPicture(file("corners.png")));
  d.begin("place");
  place(d, id, 0, 0, 48, 32);
  d.commit();
  auto bytes = io::serialize(d.snapshotForSave());
  const auto png = file("corners.png");
  const auto at = std::search(bytes.begin(), bytes.end(), png.begin(), png.end());
  ASSERT_NE(at, bytes.end());
  at[40] ^= 0x55;
  const auto back = io::deserialize(bytes.data(), bytes.size());
  EXPECT_EQ(back->list("image").size(), 1u);
  EXPECT_FALSE(back->picture(id));
}

TEST(Picture, Drawn) {
  Document d;
  const std::string id = d.addPicture(media::readPicture(file("corners.png")));
  d.begin("place");
  const EntityId image = place(d, id, 100, 50, 60, 40, 90);
  d.commit();
  draw2d::Scene scene;
  for (const auto& e : d.snapshot()) scene.put(e);
  const draw2d::Item item = draw2d::draw(scene, *scene.find(image), {});
  ASSERT_EQ(item.pictures.size(), 1u);
  const draw2d::Placed& p = item.pictures[0];
  EXPECT_EQ(p.media, id);
  EXPECT_FLOAT_EQ(p.opacity, 0.5f);
  // Turned a quarter: its bottom edge goes up, its left edge to the left.
  EXPECT_NEAR(p.along.y, 60, 1e-9);
  EXPECT_NEAR(p.up.x, -40, 1e-9);
  EXPECT_NEAR(p.uv({80, 80}).x, 0.5, 1e-9);
  EXPECT_NEAR(p.uv({70, 80}).y, 0.75, 1e-9);
  EXPECT_NEAR(item.bounds.min.x, 60, 1e-9);
  EXPECT_NEAR(item.bounds.max.y, 110, 1e-9);
  ASSERT_EQ(item.parts.size(), 1u);
  EXPECT_TRUE(item.parts[0].frame);
}

// A view on a sheet shows what lies in its window.
TEST(Picture, OnASheet) {
  Document d;
  const std::string id = d.addPicture(media::readPicture(file("corners.png")));
  d.begin("sheet");
  place(d, id, 0, 0, 480, 320);
  const EntityId sheet = d.create("sheet");
  const EntityId view = d.create("view");
  d.set(view, "owner", Ref{sheet});
  d.set(view, "kind", std::string("model"));
  d.set(view, "scale", 10.0);
  d.set(view, "target", Point{240, 160});
  d.set(view, "position", Point{100, 100});
  d.set(view, "width", 24.0);
  d.set(view, "height", 200.0);
  d.commit();
  draw2d::Scene scene;
  for (const auto& e : d.snapshot()) scene.put(e);
  sheet::Drawer drawer;
  size_t found = 0;
  for (const auto& shown : drawer.draw(scene, sheet, {})) {
    for (const auto& p : shown->item.pictures) {
      ++found;
      EXPECT_NEAR(p.at.x, 76, 1e-6);
      EXPECT_NEAR(p.along.x, 48, 1e-6);
      geom2d::Box2 b;
      for (const auto q : p.outline) b.add(q);
      EXPECT_NEAR(b.min.x, 88, 1e-3);
      EXPECT_NEAR(b.max.x, 112, 1e-3);
      EXPECT_NEAR(b.max.y - b.min.y, 32, 1e-3);
      EXPECT_NEAR(p.uv(b.min).x, 0.25, 1e-4);
    }
  }
  EXPECT_EQ(found, 1u);
}

// Every way a photo may be stored, and a picture with a transparent quarter, over a sheet of A4:
// in the preview, and in the file as poppler shows it.
TEST(Picture, Printed) {
  Document d;
  d.begin("place");
  for (int k = 1; k <= 9; ++k) {
    const std::string id = d.addPicture(media::readPicture(file(k < 9 ? "turned" + std::to_string(k) + ".jpg" : "corners.png")));
    d.set(place(d, id, 60.0 * ((k - 1) % 3), 40.0 * ((k - 1) / 3), 48, 32), "opacity", 1.0);
  }
  d.commit();
  io::PdfOptions o;
  o.paper = "A4";
  o.scale = 1;
  o.monochrome = false;
  io::PdfLayout l;
  const auto check = [&](const media::Pixels& px, const std::string& what) {
    const double k = px.width / l.width;
    const auto at = [&](double x, double y) {
      const auto p = l.area.min + (geom2d::Vec2{x, y} - l.model.min) / l.scale;
      return colourAt(px, int(p.x * k), int((l.height - p.y) * k));
    };
    for (int i = 0; i < 9; ++i) {
      const double x = 60.0 * (i % 3), y = 40.0 * (i / 3);
      const std::string seen{at(x + 12, y + 24), at(x + 36, y + 24), at(x + 12, y + 8), at(x + 36, y + 8)};
      EXPECT_EQ(seen, i < 8 ? "rgby" : "rgb?") << what << " " << i + 1;  // ?: the paper
    }
  };
  const auto preview = io::pdfPreviewPng(d, o, 1200, &l);
  check(media::decode(*media::readPicture(preview)), "preview");
  const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/pictures.pdf";
  io::exportPdf(d, path, o);
#if !defined(_WIN32)
  if (std::system("pdftoppm -v > /dev/null 2>&1") == 0) {
    const std::string base = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/pictures";
    ASSERT_EQ(std::system(("pdftoppm -r 100 -singlefile -png '" + path + "' '" + base + "'").c_str()), 0);
    std::ifstream in(base + ".png", std::ios::binary);
    check(media::decode(*media::readPicture({std::istreambuf_iterator<char>(in), {}})), "poppler");
  }
#endif
  // In black and white they are grey, and a photo isn't copied as it is.
  o.monochrome = true;
  const auto grey = media::decode(*media::readPicture(io::pdfPreviewPng(d, o, 600)));
  for (size_t i = 0; i < grey.rgba.size(); i += 4) ASSERT_EQ(grey.rgba[i], grey.rgba[i + 2]);
  const auto bytes = io::pdfBytes(d, o);
  EXPECT_EQ(std::string(bytes.begin(), bytes.end()).find("DCTDecode"), std::string::npos);
}

// DXF names pictures that lie beside it. They come back where they were, whichever way the photo is stored.
TEST(Picture, ThroughDxf) {
  namespace fs = std::filesystem;
  const fs::path dir = fs::path(AIOCAD_TEST_OUTPUT_DIR) / "dxf_pictures";
  fs::remove_all(dir);
  fs::create_directories(dir);
  Document d;
  d.begin("place");
  std::vector<EntityId> placed;
  for (int k = 1; k <= 9; ++k) {
    const std::string id = d.addPicture(media::readPicture(file(k < 9 ? "turned" + std::to_string(k) + ".jpg" : "corners.png")));
    placed.push_back(place(d, id, 100.0 * k, 50, 48, 32, 10.0 * k));
    d.set(placed.back(), "opacity", 0.75);
  }
  d.set(d.create("line"), "end", Point{10, 10});
  d.commit();
  const std::string path = (dir / "pictures.dxf").string();
  // Not asked for: left out, and said so.
  EXPECT_EQ(io::exportDxf(d, path).leftOut["image"], 9u);
  EXPECT_EQ(std::distance(fs::directory_iterator(dir), {}), 1);
  io::SheetExport with;
  with.pictures = true;
  const io::DxfReport rep = io::exportDxf(d, path, "AC1027", with);
  EXPECT_TRUE(rep.leftOut.empty());
  EXPECT_EQ(rep.converted, 10u);
  EXPECT_EQ(std::distance(fs::directory_iterator(dir), {}), 10);
  const auto back = io::importDxfFile(path);
  EXPECT_EQ(back.report.converted, 10u);
  EXPECT_TRUE(back.report.kept.empty());
  const auto images = back.document->list("image");
  ASSERT_EQ(images.size(), 9u);
  for (size_t i = 0; i < 9; ++i) {
    const Entity was = *d.get(placed[i]), now = *back.document->get(images[i]);
    EXPECT_EQ(std::get<std::string>(now.props.at("media")), std::get<std::string>(was.props.at("media")));
    EXPECT_TRUE(back.document->picture(std::get<std::string>(now.props.at("media"))));
    EXPECT_NEAR(std::get<Point>(now.props.at("position")).x, std::get<Point>(was.props.at("position")).x, 1e-6) << i;
    EXPECT_NEAR(std::get<Point>(now.props.at("position")).y, 50, 1e-6) << i;
    for (const char* k : {"width", "height", "rotation", "opacity"}) {
      EXPECT_NEAR(std::get<double>(now.props.at(k)), std::get<double>(was.props.at(k)), 1e-6) << k << i;
    }
  }
  // Without one of its pictures, the file's images are kept as they are, and written back.
  for (const auto& f : fs::directory_iterator(dir)) {
    if (f.path().extension() == ".png") {
      fs::remove(f.path());
      break;
    }
  }
  const auto kept = io::importDxfFile(path);
  EXPECT_EQ(kept.report.kept.at("IMAGE"), 9u);
  EXPECT_TRUE(kept.document->list("image").empty());
  const std::string again = (dir / "again.dxf").string();
  EXPECT_TRUE(io::exportDxf(*kept.document, again, "AC1027", with).leftOut.empty());
  EXPECT_EQ(io::importDxfFile(again).report.kept.at("IMAGE"), 9u);
  // R12 has no pictures.
  EXPECT_EQ(io::exportDxf(d, (dir / "r12.dxf").string(), "AC1009", with).leftOut["image"], 9u);
}
