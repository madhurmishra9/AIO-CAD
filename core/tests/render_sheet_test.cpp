// SPDX-License-Identifier: GPL-3.0-or-later
// Sheets in the viewport (ADR-022), through the C ABI: a part, a section and the drawing on paper.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "aiocad_core.h"

namespace {

constexpr uint32_t W = 1188, H = 840;  // an A4 across, 4 px per mm

class RenderSheet : public ::testing::Test {
 protected:
  void SetUp() override {
    if (std::getenv("AIOCAD_SKIP_RENDER_TESTS")) GTEST_SKIP() << "AIOCAD_SKIP_RENDER_TESTS set";
    ac_viewport_desc d{};
    d.width = W;
    d.height = H;
    ASSERT_EQ(ac_viewport_create(&d, &vp), AC_OK) << ac_last_error();
    ASSERT_EQ(ac_document_create(&doc), AC_OK);
    ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
    ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  }
  void TearDown() override {
    ac_viewport_destroy(vp);
    ac_document_destroy(doc);
  }
  uint64_t make(const char* type) {
    uint64_t id = 0;
    EXPECT_EQ(ac_document_create_entity(doc, type, nullptr, &id), AC_OK) << ac_last_error();
    return id;
  }
  uint64_t view(uint64_t sheet, double x, double y, double scale) {
    const uint64_t v = make("view");
    EXPECT_EQ(ac_document_set_ref(doc, v, "owner", sheet), AC_OK);
    EXPECT_EQ(ac_document_set_point(doc, v, "position", x, y), AC_OK);
    EXPECT_EQ(ac_document_set_number(doc, v, "scale", scale), AC_OK);
    return v;
  }
  void commit() { ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error(); }
  void frame(const char* name = nullptr) {
    ASSERT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK) << ac_last_error();
    ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK) << ac_last_error();
    img.assign(size_t(W) * H * 4, 0);
    uint32_t w = 0, h = 0;
    ASSERT_EQ(ac_viewport_copy_rgba(vp, img.data(), img.size(), &w, &h), AC_OK);
    if (!name) return;
    const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/" + name + ".ppm";
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
      std::fprintf(f, "P6\n%u %u\n255\n", W, H);
      for (size_t i = 0; i < size_t(W) * H; ++i) std::fwrite(&img[i * 4], 1, 3, f);
      std::fclose(f);
    }
  }
  // How dark the picture is across a line of 6 mm through (x, y), in mm of black.
  double ink(double x, double y, bool upright) const {
    double out = 0;
    for (int i = -12; i <= 12; ++i) {
      const int px = int(x * 4) + (upright ? 0 : i), py = int(H) - 1 - int(y * 4) + (upright ? i : 0);
      out += (244 - std::min<int>(244, img[(size_t(py) * W + size_t(px)) * 4])) / 244.0 / 4;  // paper is dithered
    }
    return out;
  }
  std::string shapeAt(double x, double y) const {
    char buf[1000];
    size_t len = 0;
    EXPECT_EQ(ac_viewport_shape_at(vp, x, y, 1.5, buf, sizeof buf, &len), AC_OK) << ac_last_error();
    return buf;
  }

  ac_viewport* vp = nullptr;
  ac_document* doc = nullptr;
  std::vector<uint8_t> img;
};

}  // namespace

TEST_F(RenderSheet, PartSectionAndDrawing) {
  ASSERT_EQ(ac_document_begin(doc, "part"), AC_OK);
  uint64_t body = 0;
  ASSERT_EQ(ac_document_add_box(doc, 0, 0, 0, 120, 80, 40, nullptr, &body), AC_OK);
  // A hole of 30 straight down through it.
  const uint64_t sketch = make("sketch"), circle = make("circle");
  ASSERT_EQ(ac_document_set_ref(doc, circle, "owner", sketch), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc, circle, "centre", 60, 40), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, circle, "radius", 15), AC_OK);
  const uint64_t hole = make("extrude");
  ASSERT_EQ(ac_document_set_ref(doc, hole, "sketch", sketch), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_set_ref(doc, hole, "body", body), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_set_string(doc, hole, "result", "cut"), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_set_number(doc, hole, "length", 40), AC_OK) << ac_last_error();
  commit();
  ASSERT_EQ(ac_document_begin(doc, "sheet"), AC_OK);
  const uint64_t line = make("line");
  ASSERT_EQ(ac_document_set_point(doc, line, "end", 1000, 0), AC_OK);
  const uint64_t sheet = make("sheet");
  ASSERT_EQ(ac_document_set_string(doc, sheet, "paper", "A4"), AC_OK);
  const uint64_t top = view(sheet, 60, 110, 1);
  const double from[] = {1, 0, 0, 0, 1, 0};
  ASSERT_EQ(ac_document_set_numbers(doc, top, "axes", from, 6), AC_OK);
  const uint64_t section = view(sheet, 60, 40, 1);
  ASSERT_EQ(ac_document_set_ref(doc, section, "parent", top), AC_OK);
  const double cut[] = {-10, 40, 0, 130, 40, 0};
  ASSERT_EQ(ac_document_set_points(doc, section, "cut", cut, 2), AC_OK);
  ASSERT_EQ(ac_document_set_string(doc, section, "letter", "A"), AC_OK);
  const uint64_t drawing = view(sheet, 200, 150, 20);
  ASSERT_EQ(ac_document_set_string(doc, drawing, "kind", "model"), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, drawing, "width", 80), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, drawing, "height", 30), AC_OK);
  commit();

  frame();  // the drawing, as it was
  ASSERT_EQ(ac_viewport_set_sheet(vp, sheet), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);
  ac_view_2d v{};
  ASSERT_EQ(ac_viewport_get_view_2d(vp, &v), AC_OK);
  EXPECT_NEAR(v.cx, 148.5, 1e-6);  // the paper is framed
  EXPECT_NEAR(v.cy, 105, 1e-6);
  ASSERT_EQ(ac_viewport_set_view_2d(vp, 148.5, 105, 0.25), AC_OK);

  const auto shapes = [&] { return shapeAt(120, 135); };  // the hole's rim in the top view
  ASSERT_EQ(ac_document_begin(doc, "dimension"), AC_OK);
  const std::string rim = shapes();
  ASSERT_NE(rim.find("\"edge\""), std::string::npos) << rim;
  EXPECT_NE(rim.find("{\"view\":" + std::to_string(top) + ","), std::string::npos) << rim;
  EXPECT_NE(rim.find("\"target\":{\"kind\":\"circle\",\"a\":[60,40]"), std::string::npos) << rim;
  EXPECT_NE(rim.find("\"radius\":15}"), std::string::npos) << rim;
  EXPECT_EQ(rim.substr(rim.find("\"target\"")), shapeAt(60 + 60, 110 + 40).substr(shapeAt(120, 150).find("\"target\""))) << "by its centre";
  const size_t a = rim.find("\"ref\":") + 6, b = rim.find(",\"distance\"");
  const std::string ref = "[" + rim.substr(a, b - a) + "]";
  const uint64_t dim = make("dimension");
  ASSERT_EQ(ac_document_set_ref(doc, dim, "owner", sheet), AC_OK);
  ASSERT_EQ(ac_document_set_ref(doc, dim, "view", top), AC_OK);
  ASSERT_EQ(ac_document_set_string(doc, dim, "kind", "diameter"), AC_OK);
  const double at[] = {45, 40, 0, 75, 40, 0, 85, 65, 0};
  ASSERT_EQ(ac_document_set_points(doc, dim, "points", at, 3), AC_OK);
  ASSERT_EQ(ac_document_set_shapes(doc, dim, "shapes", ref.c_str()), AC_OK) << ac_last_error();
  commit();
  frame("sheet");

  // Lines are as wide as they are printed: an edge 0.35 mm, the frame 0.5, a hatch line 0.18.
  EXPECT_NEAR(ink(60, 180, false), 0.35, 0.12);
  EXPECT_NEAR(ink(20, 60, false), 0.5, 0.12);
  EXPECT_GT(img[(size_t(H - 1 - 20 * 4) * W + 40 * 4) * 4], 240);  // white paper
  // The section is hatched beside the hole, and empty in it.
  double hatch = 0, inside = 0;
  for (int i = 0; i < 10; ++i) hatch += ink(70 + 2 * i, 60, true), inside += ink(110 + 2 * i, 60, true);
  EXPECT_GT(hatch, 1);
  EXPECT_LT(inside, 0.1);

  // What can be picked: the dimension before its view, and a view anywhere inside.
  uint64_t hit = 0;
  ASSERT_EQ(ac_viewport_pick(vp, 100, 170, 1, &hit), AC_OK);
  EXPECT_EQ(hit, top);
  ASSERT_EQ(ac_viewport_pick(vp, 10, 105, 1, &hit), AC_OK);
  EXPECT_EQ(hit, 0u);  // the frame isn't an object
  ASSERT_EQ(ac_viewport_view_at(vp, 230, 155, &hit), AC_OK);
  EXPECT_EQ(hit, drawing);
  EXPECT_EQ(shapeAt(230, 155), "null");
  // The drawing's line ends 50 mm along, and is snapped to with its own id.
  ac_snap snap{};
  ASSERT_EQ(ac_viewport_snap(vp, 239.7, 150.3, 2, AC_SNAP_ENDPOINT, 0, 0, 0, 10, &snap), AC_OK);
  EXPECT_EQ(snap.kind, 0u);  // cut off by the window
  ASSERT_EQ(ac_viewport_snap(vp, 200.4, 150.3, 2, AC_SNAP_ENDPOINT, 0, 0, 0, 10, &snap), AC_OK);
  EXPECT_EQ(snap.id, line);
  EXPECT_NEAR(snap.x, 200, 1e-9);
  // The part's corner.
  EXPECT_NE(shapeAt(60.5, 110.5).find("\"vertex\""), std::string::npos) << shapeAt(60.5, 110.5);

  // Moving the dimension moves its text; what it is on stays.
  const auto drawnPoints = [&](uint64_t id) {
    std::vector<double> xy(8);
    size_t n = 0;
    EXPECT_EQ(ac_viewport_drawn_points(vp, id, xy.data(), 4, &n), AC_OK) << ac_last_error();
    xy.resize(2 * n);
    return xy;
  };
  const auto before = drawnPoints(dim);
  ASSERT_EQ(before.size(), 6u);
  EXPECT_NEAR((before[0] + before[2]) / 2, 120, 1e-9);  // the hole's middle on paper
  uint64_t moved = 0;
  size_t n = 0;
  ASSERT_EQ(ac_document_begin(doc, "move"), AC_OK);
  ASSERT_EQ(ac_edit_transform(doc, &dim, 1, 1, 0, 0, 1, 5, 7, 0, nullptr, &moved, 1, &n), AC_OK) << ac_last_error();
  commit();
  frame();
  const auto after = drawnPoints(dim);
  ASSERT_EQ(after.size(), 6u);
  EXPECT_NEAR((after[0] + after[2]) / 2, 120, 1e-9);
  EXPECT_NEAR(after[4] - before[4], 5, 1e-9);
  EXPECT_NEAR(after[5] - before[5], 7, 1e-9);
  EXPECT_TRUE(drawnPoints(12345).empty());

  // The hole grows: the view and its dimension follow.
  ASSERT_EQ(ac_document_begin(doc, "bigger"), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, circle, "radius", 25), AC_OK);
  commit();
  frame("sheet_bigger");
  inside = 0;
  for (int i = 0; i < 10; ++i) inside += ink(98 + 1 * i, 60, true);
  EXPECT_LT(inside, 0.1);
  EXPECT_NE(shapeAt(120, 125).find("\"edge\""), std::string::npos);
  char said[64];
  size_t len = 0;
  double size = 0;
  ASSERT_EQ(ac_dimension_text(doc, dim, said, sizeof said, &len, &size), AC_OK);
  EXPECT_NEAR(size, 50, 1e-9);

  // Back to the drawing.
  ASSERT_EQ(ac_viewport_set_sheet(vp, 0), AC_OK);
  frame("sheet_left");
  ASSERT_EQ(ac_viewport_pick(vp, 500, 0, 5, &hit), AC_OK);
  EXPECT_EQ(hit, line);
}

// The app names the sheet before it turns to 2D: what was framed in between must not stay.
TEST_F(RenderSheet, FramedWhicheverComesFirst) {
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 0), AC_OK);
  ASSERT_EQ(ac_document_begin(doc, "part"), AC_OK);
  uint64_t body = 0;
  ASSERT_EQ(ac_document_add_box(doc, 0, 0, 0, 5000, 80, 40, nullptr, &body), AC_OK);
  const uint64_t sheet = make("sheet");
  ASSERT_EQ(ac_document_set_string(doc, sheet, "paper", "A4"), AC_OK);
  commit();
  frame();
  const auto framed = [&] {
    ac_view_2d v{};
    EXPECT_EQ(ac_viewport_get_view_2d(vp, &v), AC_OK);
    EXPECT_NEAR(v.cx, 148.5, 1);
    EXPECT_NEAR(v.cy, 105, 1);
    EXPECT_NEAR(v.mm_per_pixel, 297 / (W * 0.9), 0.02);
  };
  ASSERT_EQ(ac_viewport_set_sheet(vp, sheet), AC_OK);
  frame();  // all of it is drawn while still in 3D
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  frame();
  framed();
  // Away and back: as it was left.
  ASSERT_EQ(ac_viewport_set_view_2d(vp, 50, 50, 0.1), AC_OK);
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 0), AC_OK);
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  frame();
  ac_view_2d v{};
  ASSERT_EQ(ac_viewport_get_view_2d(vp, &v), AC_OK);
  EXPECT_NEAR(v.cx, 50, 1e-6);
  // The other way round.
  ASSERT_EQ(ac_viewport_set_sheet(vp, 0), AC_OK);
  frame();
  ASSERT_EQ(ac_viewport_set_sheet(vp, sheet), AC_OK);
  frame();
  framed();
}
