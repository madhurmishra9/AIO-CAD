// SPDX-License-Identifier: GPL-3.0-or-later
// The 2D plan view (M2 step 6): wide lines in layer colours, dash patterns, line weights, layer
// visibility, picking, window and crossing selection, highlights and zooming about a point.
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "aiocad_core.h"

namespace {

constexpr uint32_t W = 400, H = 300;

struct Rgb {
  int r = 0, g = 0, b = 0;
};

class RenderDraft : public ::testing::Test {
 protected:
  void SetUp() override {
    if (std::getenv("AIOCAD_SKIP_RENDER_TESTS")) GTEST_SKIP() << "AIOCAD_SKIP_RENDER_TESTS set";
    ac_viewport_desc d{};
    d.width = W;
    d.height = H;
    ASSERT_EQ(ac_viewport_create(&d, &vp), AC_OK) << ac_last_error();
    ASSERT_EQ(ac_document_create(&doc), AC_OK);
  }
  void TearDown() override {
    ac_viewport_destroy(vp);
    ac_document_destroy(doc);
  }

  void frame(const char* name = nullptr) {
    ASSERT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK) << ac_last_error();
    ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK) << ac_last_error();
    img.assign(size_t(W) * H * 4, 0);
    uint32_t w = 0, h = 0;
    ASSERT_EQ(ac_viewport_copy_rgba(vp, img.data(), img.size(), &w, &h), AC_OK);
    ASSERT_EQ(ac_viewport_get_view_2d(vp, &view), AC_OK);
    if (name) {
      const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/" + name + ".ppm";
      if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fprintf(f, "P6\n%u %u\n255\n", W, H);
        for (size_t i = 0; i < size_t(W) * H; ++i) std::fwrite(&img[i * 4], 1, 3, f);
        std::fclose(f);
      }
    }
  }
  // The pixel showing world point (x, y).
  Rgb at(double x, double y) const {
    const int px = int(std::floor((x - view.cx) / view.mm_per_pixel + W / 2.0));
    const int py = int(std::floor(H / 2.0 - (y - view.cy) / view.mm_per_pixel));
    if (px < 0 || py < 0 || px >= int(W) || py >= int(H)) return {-1, -1, -1};
    const size_t i = (size_t(py) * W + size_t(px)) * 4;
    return {img[i], img[i + 1], img[i + 2]};
  }
  Rgb at2(uint32_t px, uint32_t py) const {  // the pixel at column px, row py (top first)
    const size_t i = (size_t(py) * W + size_t(px)) * 4;
    return {img[i], img[i + 1], img[i + 2]};
  }
  static bool red(Rgb c) { return c.r > 150 && c.g < 110 && c.b < 110; }
  static bool green(Rgb c) { return c.g > 100 && c.r < 90 && c.b < 110; }
  static bool paper(Rgb c) { return c.r > 200 && c.g > 200 && c.b > 200; }
  static bool dark(Rgb c) { return c.r < 120 && c.g < 120 && c.b < 140; }
  // Pixels within `radius` of world (x, y) that satisfy `pred`.
  template <class F>
  int around(double x, double y, int radius, F pred) const {
    int n = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
      for (int dx = -radius; dx <= radius; ++dx) {
        if (pred(at(x + dx * view.mm_per_pixel, y + dy * view.mm_per_pixel))) ++n;
      }
    }
    return n;
  }

  uint64_t line(double x0, double y0, double x1, double y1, uint64_t layer = 0) {
    uint64_t id = 0;
    EXPECT_EQ(ac_document_create_entity(doc, "line", nullptr, &id), AC_OK);
    EXPECT_EQ(ac_document_set_point(doc, id, "start", x0, y0), AC_OK);
    EXPECT_EQ(ac_document_set_point(doc, id, "end", x1, y1), AC_OK);
    if (layer) EXPECT_EQ(ac_document_set_ref(doc, id, "layer", layer), AC_OK);
    return id;
  }

  ac_viewport* vp = nullptr;
  ac_document* doc = nullptr;
  std::vector<uint8_t> img;
  ac_view_2d view{};
};

}  // namespace

// Pictures lie under what is drawn, the right way up, and fade towards the paper.
TEST_F(RenderDraft, Pictures) {
  std::ifstream in(std::string(AIOCAD_FIXTURES_DIR) + "/pictures/turned6.jpg", std::ios::binary);
  const std::vector<char> bytes{std::istreambuf_iterator<char>(in), {}};
  char id[65];
  int32_t w = 0, h = 0;
  ASSERT_EQ(ac_document_add_picture(doc, reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), id, sizeof id, &w, &h), AC_OK)
      << ac_last_error();
  EXPECT_EQ(w, 48);
  EXPECT_EQ(h, 32);
  EXPECT_EQ(ac_document_picture_size(doc, id, &w, &h), AC_OK);
  EXPECT_EQ(ac_document_picture_size(doc, "nothing", &w, &h), AC_ERR_NOT_FOUND);
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_set_grid(vp, 0), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_begin(doc, "picture"), AC_OK);
  const uint64_t over = line(0, 160, 480, 160);  // drawn first
  ASSERT_EQ(ac_document_set_colour(doc, over, "colour", 0x000000FF), AC_OK);
  uint64_t image = 0;
  ASSERT_EQ(ac_document_create_entity(doc, "image", nullptr, &image), AC_OK);
  ASSERT_EQ(ac_document_set_string(doc, image, "media", id), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, image, "width", 480), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, image, "height", 320), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, image, "opacity", 1), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  frame("draft_picture");
  const Rgb r = at(100, 240), g = at(380, 240), b = at(100, 80), y = at(380, 80);
  EXPECT_NEAR(r.r, 230, 12);
  EXPECT_NEAR(r.g, 20, 12);
  EXPECT_NEAR(g.g, 180, 12);
  EXPECT_NEAR(b.b, 220, 12);
  EXPECT_NEAR(y.r, 240, 12);
  EXPECT_NEAR(y.g, 220, 12);
  EXPECT_GT(around(100, 160, 2, dark), 3);
  ASSERT_EQ(ac_document_begin(doc, "fade"), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, image, "opacity", 0.2), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  frame();
  EXPECT_GT(at(100, 80).r, 170);
  ASSERT_EQ(ac_document_undo(doc), AC_OK);
  ASSERT_EQ(ac_document_undo(doc), AC_OK);  // gone
  frame();
  EXPECT_TRUE(paper(at(100, 80)));
  ASSERT_EQ(ac_document_redo(doc), AC_OK);
  frame();
  EXPECT_NEAR(at(100, 80).b, 220, 12);
}

// A change of zoom redraws curves only; a line drawn at the same moment must not get lost in it.
TEST_F(RenderDraft, EditsWhileZooming) {
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_set_grid(vp, 0), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_set_view_2d(vp, 0, 0, 1), AC_OK);
  frame();
  constexpr int kLines = 60;
  for (int k = 0; k < kLines; ++k) {
    ASSERT_EQ(ac_viewport_set_view_2d(vp, 0, 0, k % 2 ? 1 : 0.01), AC_OK);
    ASSERT_EQ(ac_document_begin(doc, "line"), AC_OK);
    const uint64_t id = line(-190 + 6 * k, -100, -190 + 6 * k, 100);
    ASSERT_EQ(ac_document_set_colour(doc, id, "colour", 0x000000FF), AC_OK);
    ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  }
  ASSERT_EQ(ac_viewport_set_view_2d(vp, 0, 0, 1), AC_OK);
  frame();
  int missing = 0;
  for (int k = 0; k < kLines; ++k) missing += around(-190 + 6 * k, 20, 2, dark) == 0;
  EXPECT_EQ(missing, 0);
}

// A building's dashes, millimetres long, still show when the whole of it is in view.
TEST_F(RenderDraft, FineDashesAreDrawnCoarser) {
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_begin(doc, "drawing"), AC_OK);
  const uint64_t dashed = line(0, 4000, 20000, 4000);
  ASSERT_EQ(ac_document_set_colour(doc, dashed, "colour", 0x000000FF), AC_OK);
  ASSERT_EQ(ac_document_set_string(doc, dashed, "linetype", "dashed"), AC_OK);
  const uint64_t solid = line(0, 0, 20000, 0);
  ASSERT_EQ(ac_document_set_colour(doc, solid, "colour", 0x000000FF), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  frame("draft_fine_dashes");
  int on = 0, off = 0, gaps = 0;
  for (double x = 500; x < 19500; x += view.mm_per_pixel) {
    (paper(at(x, 4000)) ? off : on)++;
    if (paper(at(x, 0))) ++gaps;
  }
  EXPECT_GT(on, 100);
  EXPECT_GT(off, 50);
  EXPECT_EQ(gaps, 0);
}

TEST_F(RenderDraft, LinesLayersPickingAndZoom) {
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_begin(doc, "drawing"), AC_OK);
  uint64_t redLayer = 0;
  ASSERT_EQ(ac_document_create_entity(doc, "layer", "Red", &redLayer), AC_OK);
  ASSERT_EQ(ac_document_set_colour(doc, redLayer, "colour", 0xE02010FF), AC_OK);
  const uint64_t redLine = line(0, 0, 200, 0, redLayer);
  const uint64_t dashed = line(0, 40, 200, 40);
  ASSERT_EQ(ac_document_set_colour(doc, dashed, "colour", 0x000000FF), AC_OK);
  ASSERT_EQ(ac_document_set_string(doc, dashed, "linetype", "dashed"), AC_OK);
  const uint64_t heavy = line(0, 80, 200, 80);
  ASSERT_EQ(ac_document_set_colour(doc, heavy, "colour", 0x000000FF), AC_OK);
  ASSERT_EQ(ac_document_set_int(doc, heavy, "lineweight", 200), AC_OK);  // 2 mm: 8 px
  uint64_t circle = 0;
  ASSERT_EQ(ac_document_create_entity(doc, "circle", nullptr, &circle), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc, circle, "centre", 100, 130), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, circle, "radius", 20), AC_OK);
  ASSERT_EQ(ac_document_set_colour(doc, circle, "colour", 0x10A030FF), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  frame("draft_lines");

  ASSERT_EQ(view.active, 1);
  EXPECT_GT(view.mm_per_pixel, 0.3);  // framed: 200 x 150 mm in 400 x 300 px with a margin
  EXPECT_LT(view.mm_per_pixel, 1.0);
  EXPECT_TRUE(red(at(100, 0))) << at(100, 0).r << "," << at(100, 0).g << "," << at(100, 0).b;
  EXPECT_TRUE(green(at(100, 150)) || green(at(100, 149.6)));
  EXPECT_TRUE(paper(at(100, 20)));
  // The dashed line has dashes and gaps (12.7 / 6.35 mm).
  int on = 0, off = 0;
  for (double x = 5; x < 195; x += view.mm_per_pixel) (dark(at(x, 40)) ? on : off)++;
  EXPECT_GT(on, 100);
  EXPECT_GT(off, 50);
  // The 2 mm line is about 8 px wide; the 0.25 mm default is about 1.
  int heavyRows = 0, thinRows = 0;
  for (int k = -8; k <= 8; ++k) {
    if (dark(at(100, 80 + k * view.mm_per_pixel))) ++heavyRows;
    if (red(at(100, k * view.mm_per_pixel))) ++thinRows;
  }
  EXPECT_GE(heavyRows, 7);
  EXPECT_LE(heavyRows, 10);
  EXPECT_GE(thinRows, 1);
  EXPECT_LE(thinRows, 3);

  // Picking: nearest within the tolerance.
  uint64_t id = 0;
  ASSERT_EQ(ac_viewport_pick(vp, 100, 1, 2, &id), AC_OK);
  EXPECT_EQ(id, redLine);
  ASSERT_EQ(ac_viewport_pick(vp, 100, 20, 2, &id), AC_OK);
  EXPECT_EQ(id, 0u);
  ASSERT_EQ(ac_viewport_pick(vp, 121, 130, 2, &id), AC_OK);
  EXPECT_EQ(id, circle);
  size_t n = 0;
  uint64_t ids[8] = {};
  ASSERT_EQ(ac_viewport_pick_box(vp, 70, 100, 130, 160, 0, ids, 8, &n), AC_OK);  // window
  ASSERT_EQ(n, 1u);
  EXPECT_EQ(ids[0], circle);
  ASSERT_EQ(ac_viewport_pick_box(vp, 90, -10, 110, 45, 0, ids, 8, &n), AC_OK);  // nothing inside
  EXPECT_EQ(n, 0u);
  ASSERT_EQ(ac_viewport_pick_box(vp, 90, -10, 110, 45, 1, ids, 8, &n), AC_OK);  // crossing
  ASSERT_EQ(n, 2u);
  EXPECT_EQ(ids[0], redLine);
  EXPECT_EQ(ids[1], dashed);

  // Snaps through the viewport: the circle's quadrant, the line's end, grid otherwise.
  ac_snap sn{};
  ASSERT_EQ(ac_viewport_snap(vp, 119, 131, 3, 0xFFFFFFFFu & ~AC_SNAP_GRID, 0, 0, 0, 10, &sn), AC_OK);
  EXPECT_EQ(sn.kind, AC_SNAP_QUADRANT);
  EXPECT_EQ(sn.x, 120);
  EXPECT_EQ(sn.id, circle);
  ASSERT_EQ(ac_viewport_snap(vp, 199, 1, 3, AC_SNAP_ENDPOINT, 0, 0, 0, 10, &sn), AC_OK);
  EXPECT_EQ(sn.kind, AC_SNAP_ENDPOINT);
  EXPECT_EQ(sn.x, 200);
  ASSERT_EQ(ac_viewport_snap(vp, 63, 22, 3, AC_SNAP_ENDPOINT | AC_SNAP_GRID, 0, 0, 0, 10, &sn), AC_OK);
  EXPECT_EQ(sn.kind, AC_SNAP_GRID);
  EXPECT_EQ(sn.x, 60);
  EXPECT_EQ(sn.y, 20);
  ASSERT_EQ(ac_viewport_snap(vp, 60, 1, 3, AC_SNAP_PERPENDICULAR, 1, 60, 30, 10, &sn), AC_OK);
  EXPECT_EQ(sn.kind, AC_SNAP_PERPENDICULAR);
  EXPECT_EQ(sn.y, 0);

  // Hidden layers: not drawn, not picked; shown again without a redraw.
  ASSERT_EQ(ac_document_begin(doc, "hide"), AC_OK);
  ASSERT_EQ(ac_document_set_bool(doc, redLayer, "visible", 0), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  frame("draft_hidden");
  EXPECT_EQ(around(100, 0, 3, red), 0);
  ASSERT_EQ(ac_viewport_pick(vp, 100, 1, 2, &id), AC_OK);
  EXPECT_EQ(id, 0u);
  ASSERT_EQ(ac_document_undo(doc), AC_OK);
  frame();
  EXPECT_GT(around(100, 0, 3, red), 0);

  // Selection highlight: a blue halo around the circle.
  auto halo = [](Rgb c) { return c.b > c.r + 40 && c.b > 150; };
  EXPECT_EQ(around(100, 150, 4, halo), 0);
  ASSERT_EQ(ac_viewport_set_selection(vp, &circle, 1), AC_OK);
  frame("draft_selected");
  EXPECT_GT(around(100, 150, 4, halo), 5);
  ASSERT_EQ(ac_viewport_set_selection(vp, nullptr, 0), AC_OK);
  frame();
  EXPECT_EQ(around(100, 150, 4, halo), 0);

  // Tints: another colour, with the line type kept, until they are cleared.
  const uint64_t tinted[] = {redLine, dashed};
  const uint32_t greens[] = {0x10A030FF, 0x10A030FF};
  ASSERT_EQ(ac_viewport_set_tints(vp, tinted, greens, 2), AC_OK) << ac_last_error();
  frame("draft_tinted");
  EXPECT_TRUE(green(at(100, 0)));
  int dashes = 0, gaps = 0;
  for (double x = 5; x < 195; x += view.mm_per_pixel) {
    const Rgb c = at(x, 40);  // a thin line is blended with the paper
    (c.g > c.r + 40 && c.g > c.b + 40 ? dashes : gaps)++;
  }
  EXPECT_GT(dashes, 100);
  EXPECT_GT(gaps, 50);
  EXPECT_TRUE(dark(at(100, 80)));
  ASSERT_EQ(ac_viewport_set_tints(vp, nullptr, nullptr, 0), AC_OK);
  frame();
  EXPECT_TRUE(red(at(100, 0)));

  // Zoom about a point: the world point under it stays there.
  const double mpp = view.mm_per_pixel;
  const float px = float((100 - view.cx) / mpp + W / 2.0), py = float(H / 2.0 - (130 - view.cy) / mpp);
  ASSERT_EQ(ac_viewport_zoom_at(vp, 0.25f, px, py), AC_OK);
  frame("draft_zoomed");
  EXPECT_NEAR(view.mm_per_pixel, mpp * 0.25, 1e-9);
  // Pixels are floats: rounding one to a float moves it by up to 8e-6 px here, and zooming in 4x
  // makes that 4 times as much.
  EXPECT_NEAR((100 - view.cx) / view.mm_per_pixel + W / 2.0, px, 3.2e-5);
  EXPECT_NEAR(H / 2.0 - (130 - view.cy) / view.mm_per_pixel, py, 3.2e-5);
  // Zoomed in 4x, the circle was redrawn finer and still lies on its radius.
  EXPECT_TRUE(green(at(100, 110)) || green(at(100, 110.1)));  // the bottom (the top is out of view)
  EXPECT_TRUE(green(at(80, 130)) || green(at(80.1, 130)));
  // Anywhere on the circle (not only at chord ends) the stroke is within a pixel of the radius.
  auto greenish = [](Rgb c) { return c.g > c.r + 30 && c.g > c.b + 20; };
  for (double a : {0.1, 0.3, 0.45, 0.7}) {
    EXPECT_GT(around(100 - 20 * std::cos(a), 130 - 20 * std::sin(a), 1, greenish), 0) << a;
  }
  ASSERT_EQ(ac_viewport_pan(vp, 10, 0), AC_OK);
  frame();
  EXPECT_NEAR(view.cx, 100 - (px - W / 2.0) * view.mm_per_pixel - 10 * view.mm_per_pixel, 1e-6);
}

TEST_F(RenderDraft, FarFromTheOriginAndBlocks) {
  // Site coordinates: a 10 m square 5 km from the origin, drawn as precisely as one at the origin.
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
  ASSERT_EQ(ac_document_begin(doc, "site"), AC_OK);
  const double X = 5e6, Y = 3e6;
  line(X, Y, X + 10, Y);
  line(X + 10, Y, X + 10, Y + 10);
  uint64_t block = 0, member = 0, insert = 0;
  ASSERT_EQ(ac_document_create_entity(doc, "block", "tick", &block), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc, "line", nullptr, &member), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc, member, "end", 2, 0), AC_OK);
  ASSERT_EQ(ac_document_set_ref(doc, member, "owner", block), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc, "insert", nullptr, &insert), AC_OK);
  ASSERT_EQ(ac_document_set_ref(doc, insert, "block", block), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc, insert, "position", X, Y + 10), AC_OK);
  ASSERT_EQ(ac_document_set_colour(doc, insert, "colour", 0xE02010FF), AC_OK);  // members inherit
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);
  ASSERT_EQ(ac_viewport_fit_all(vp), AC_OK);
  frame("draft_site");
  EXPECT_NEAR(view.cx, X + 5, 0.01);
  EXPECT_TRUE(red(at(X + 1, Y + 10)));  // the insert, in its colour
  int drawn = 0;
  for (double y = Y + 1; y < Y + 9; y += view.mm_per_pixel) drawn += paper(at(X + 10, y)) ? 0 : 1;
  EXPECT_GT(drawn, int(7 / view.mm_per_pixel));  // a crisp vertical line, not jittered
  uint64_t id = 0;
  ASSERT_EQ(ac_viewport_pick(vp, X + 1, Y + 10.01, 0.1, &id), AC_OK);
  EXPECT_EQ(id, insert);  // the insert is picked, not its member

  // Editing the block redraws its inserts.
  ASSERT_EQ(ac_document_begin(doc, "longer tick"), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc, member, "end", 6, 0), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  frame();
  EXPECT_TRUE(red(at(X + 5, Y + 10)));
}

// Regression guard for M2 acceptance 9 (50k entities pan and zoom at >= 45 fps on a phone): CI
// measures it on lavapipe (a CPU rasteriser), so the bounds here are loose; the numbers are
// printed for docs/demos/M2.md.
TEST_F(RenderDraft, FiftyThousandEntities) {
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_document_begin(doc, "many"), AC_OK);
  uint64_t layers[4] = {};
  const uint32_t colours[4] = {0xE02010FF, 0x10A030FF, 0x2050D0FF, 0x000000FF};
  for (int k = 0; k < 4; ++k) {
    ASSERT_EQ(ac_document_create_entity(doc, "layer", ("L" + std::to_string(k)).c_str(), &layers[k]), AC_OK);
    ASSERT_EQ(ac_document_set_colour(doc, layers[k], "colour", colours[k]), AC_OK);
  }
  uint64_t first = 0;
  const int count = std::getenv("AIOCAD_BENCH_N") ? std::atoi(std::getenv("AIOCAD_BENCH_N")) : 50000;
  const auto build0 = std::chrono::steady_clock::now();
  for (int i = 0; i < count; ++i) {
    const double x = (i % 250) * 8.0, y = (i / 250) * 8.0;
    uint64_t id = 0;
    const int kind = i % 5;
    if (kind < 3) {
      id = line(x, y, x + 6, y + (kind - 1) * 3.0, layers[i % 4]);
    } else if (kind == 3) {
      ASSERT_EQ(ac_document_create_entity(doc, "circle", nullptr, &id), AC_OK);
      ASSERT_EQ(ac_document_set_point(doc, id, "centre", x + 3, y + 3), AC_OK);
      ASSERT_EQ(ac_document_set_number(doc, id, "radius", 2.5), AC_OK);
      ASSERT_EQ(ac_document_set_ref(doc, id, "layer", layers[i % 4]), AC_OK);
    } else {
      ASSERT_EQ(ac_document_create_entity(doc, "arc", nullptr, &id), AC_OK);
      ASSERT_EQ(ac_document_set_point(doc, id, "centre", x + 3, y + 3), AC_OK);
      ASSERT_EQ(ac_document_set_number(doc, id, "radius", 3), AC_OK);
      ASSERT_EQ(ac_document_set_ref(doc, id, "layer", layers[i % 4]), AC_OK);
    }
    if (i == 0) first = id;
  }
  const auto build1 = std::chrono::steady_clock::now();
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  std::printf("[ benchmark ] %d entities: create %.0f ms, commit %.0f ms\n", count,
              std::chrono::duration<double, std::milli>(build1 - build0).count(),
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - build1).count());

  using Clock = std::chrono::steady_clock;
  auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
  auto t0 = Clock::now();
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
  ASSERT_EQ(ac_viewport_wait_idle(vp, 120000), AC_OK) << ac_last_error();
  const double loadMs = ms(Clock::now() - t0);
  frame("draft_50k");
  EXPECT_FALSE(paper(at(3 + 2.5, 3)));  // the first circle... is a line: i = 0
  // Pan: one frame per step.
  t0 = Clock::now();
  constexpr int kFrames = 20;
  for (int k = 0; k < kFrames; ++k) {
    ASSERT_EQ(ac_viewport_pan(vp, 5, 3), AC_OK);
    ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK);
  }
  const double panMs = ms(Clock::now() - t0) / kFrames;
  // One edit: its batch is rebuilt, nothing else.
  t0 = Clock::now();
  ASSERT_EQ(ac_document_begin(doc, "move one"), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc, first, "end", 50, 50), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  ASSERT_EQ(ac_viewport_wait_idle(vp, 60000), AC_OK);
  ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK);
  const double editMs = ms(Clock::now() - t0);
  uint64_t id = 0;
  t0 = Clock::now();
  for (int k = 0; k < 100; ++k) ASSERT_EQ(ac_viewport_pick(vp, 25, 25, 0.5, &id), AC_OK);
  const double pickMs = ms(Clock::now() - t0) / 100;
  EXPECT_EQ(id, first);
  std::printf("[ benchmark ] %d entities: first draw %.0f ms, pan frame %.1f ms (%.0f fps), edit %.0f ms, "
              "pick %.3f ms (%u x %u, lavapipe)\n",
              count, loadMs, panMs, 1000.0 / panMs, editMs, pickMs, W, H);
  EXPECT_LT(loadMs, 30000);
  EXPECT_LT(panMs, 1000);
  EXPECT_LT(editMs, 5000);
  EXPECT_LT(pickMs, 5);
}

// The same amount in a building of three floors (M6b): each has 300 walls in a grid with a door in
// every third one, and a third of the 50,000 objects. As above, the bounds are loose.
TEST_F(RenderDraft, ThreeFloors) {
  using Clock = std::chrono::steady_clock;
  auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
  ASSERT_EQ(ac_document_begin(doc, "building"), AC_OK);
  uint64_t floors[3] = {};
  for (int f = 1; f < 3; ++f) ASSERT_EQ(ac_plan_add_floor(doc, ("F" + std::to_string(f)).c_str(), floors[f - 1], 1, &floors[f]), AC_OK) << ac_last_error();
  uint64_t moved = 0;
  constexpr double kCell = 4000;
  constexpr int kCells = 12;
  for (int f = 0; f < 3; ++f) {
    int made = 0;
    for (int dir = 0; dir < 2; ++dir) {
      for (int i = 0; i <= kCells && made < 300; ++i) {
        for (int j = 0; j < kCells && made < 300; ++j, ++made) {
          uint64_t wall = 0;
          ASSERT_EQ(ac_document_create_entity(doc, "wall", nullptr, &wall), AC_OK);
          ASSERT_EQ(ac_document_set_point(doc, wall, "start", (dir ? i : j) * kCell, (dir ? j : i) * kCell), AC_OK);
          ASSERT_EQ(ac_document_set_point(doc, wall, "end", (dir ? i : j + 1) * kCell, (dir ? j + 1 : i) * kCell), AC_OK);
          ASSERT_EQ(ac_document_set_ref(doc, wall, "owner", floors[f]), AC_OK);
          if (f == 1 && !moved) moved = wall;
          if (made % 3) continue;
          uint64_t door = 0;
          ASSERT_EQ(ac_document_create_entity(doc, "opening", nullptr, &door), AC_OK);
          ASSERT_EQ(ac_document_set_ref(doc, door, "wall", wall), AC_OK);
          ASSERT_EQ(ac_document_set_ref(doc, door, "owner", floors[f]), AC_OK);
          ASSERT_EQ(ac_document_set_number(doc, door, "offset", kCell / 2), AC_OK);
        }
      }
    }
    for (int i = 0; i < 16667; ++i) {
      const uint64_t id = line((i % 130) * 360, (i / 130) * 360, (i % 130) * 360 + 250, (i / 130) * 360 + (i % 3) * 100, 0);
      ASSERT_EQ(ac_document_set_ref(doc, id, "owner", floors[f]), AC_OK);
    }
  }
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();

  // The plan, and a change of floor.
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  auto t = Clock::now();
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
  ASSERT_EQ(ac_viewport_wait_idle(vp, 120000), AC_OK) << ac_last_error();
  const double first = ms(Clock::now() - t);
  t = Clock::now();
  ASSERT_EQ(ac_viewport_set_floor(vp, floors[1], 0), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_wait_idle(vp, 120000), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK);
  const double change = ms(Clock::now() - t);
  frame("floors_50k");
  constexpr int kFrames = 10;
  t = Clock::now();
  for (int k = 0; k < kFrames; ++k) {
    ASSERT_EQ(ac_viewport_pan(vp, 5, 3), AC_OK);
    ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK);
  }
  const double pan = ms(Clock::now() - t) / kFrames;
  // One wall is thicker: the plan of its floor alone is worked out again.
  const auto thicker = [&](double v) {
    t = Clock::now();
    ASSERT_EQ(ac_document_begin(doc, "thicker"), AC_OK);
    ASSERT_EQ(ac_document_set_number(doc, moved, "thickness", v), AC_OK);
    ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
    ASSERT_EQ(ac_viewport_wait_idle(vp, 60000), AC_OK);
    ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK);
  };
  thicker(300);
  const double edit = ms(Clock::now() - t);
  // The whole building in 3D.
  t = Clock::now();
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 0), AC_OK);
  ASSERT_EQ(ac_viewport_look_from(vp, -60, 35), AC_OK);
  ASSERT_EQ(ac_viewport_wait_idle(vp, 120000), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK);
  const double solid = ms(Clock::now() - t);
  frame("floors_50k_3d");
  t = Clock::now();
  for (int k = 0; k < kFrames; ++k) {
    ASSERT_EQ(ac_viewport_orbit(vp, 5, 1), AC_OK);
    ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK);
  }
  const double orbit = ms(Clock::now() - t) / kFrames;
  thicker(400);
  const double edit3d = ms(Clock::now() - t);
  std::printf("[ benchmark ] three floors, 900 walls, 50,000 lines: first draw %.0f ms, change of floor %.0f ms, pan frame %.1f ms, "
              "wall edit %.0f ms; in 3D: change of view %.0f ms, orbit frame %.1f ms, wall edit %.0f ms (%u x %u, lavapipe)\n",
              first, change, pan, edit, solid, orbit, edit3d, W, H);
  EXPECT_LT(first, 30000);
  EXPECT_LT(change, 10000);
  EXPECT_LT(pan, 1000);
  EXPECT_LT(edit, 5000);
  EXPECT_LT(solid, 30000);
  EXPECT_LT(orbit, 1000);
  EXPECT_LT(edit3d, 5000);
}

TEST_F(RenderDraft, Dimensions) {
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_begin(doc, "dims"), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, AC_ENTITY_DOCUMENT, "dim_text_height", 8), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, AC_ENTITY_DOCUMENT, "dim_arrow_size", 8), AC_OK);
  line(0, 0, 160, 0);
  uint64_t dim = 0;
  ASSERT_EQ(ac_document_create_entity(doc, "dimension", nullptr, &dim), AC_OK);
  ASSERT_EQ(ac_document_set_string(doc, dim, "kind", "aligned"), AC_OK);
  const double pts[] = {0, 0, 0, 160, 0, 0, 80, 40, 0};
  ASSERT_EQ(ac_document_set_points(doc, dim, "points", pts, 3), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_set_colour(doc, dim, "colour", 0x000000FF), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  frame("draft_dimension");

  EXPECT_TRUE(dark(at(40, 40)) || around(40, 40, 1, dark) > 0);   // the dimension line
  EXPECT_TRUE(around(0, 20, 1, dark) > 0);                        // an extension line
  // "160" above the line, centred: ink between y = 41 and 49, little beyond.
  int ink = 0;
  for (double y = 41.5; y < 49; y += view.mm_per_pixel) {
    for (double x = 66; x < 94; x += view.mm_per_pixel) ink += dark(at(x, y));
  }
  EXPECT_GT(ink, 30);
  // The arrowheads are filled: the middle of one is dark.
  EXPECT_TRUE(around(4, 40, 1, dark) >= 3);
  uint64_t picked = 0;
  ASSERT_EQ(ac_viewport_pick(vp, 120, 40.2, 1.0, &picked), AC_OK);
  EXPECT_EQ(picked, dim);
}

TEST_F(RenderDraft, SolidAndPatternedHatches) {
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_begin(doc, "hatches"), AC_OK);
  // A red solid square with a square island, and a green ANSI31-style square beside it.
  uint64_t solid = 0, lined = 0;
  ASSERT_EQ(ac_document_create_entity(doc, "hatch", nullptr, &solid), AC_OK);
  const double sv[] = {0, 0, 0, 100, 0, 0, 100, 100, 0, 0, 100, 0, 30, 30, 0, 70, 30, 0, 70, 70, 0, 30, 70, 0};
  ASSERT_EQ(ac_document_set_points(doc, solid, "vertices", sv, 8), AC_OK) << ac_last_error();
  const double sl[] = {4, 4};
  ASSERT_EQ(ac_document_set_numbers(doc, solid, "loops", sl, 2), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_set_colour(doc, solid, "colour", 0xE02010FF), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc, "hatch", nullptr, &lined), AC_OK);
  const double lv[] = {150, 0, 0, 250, 0, 0, 250, 100, 0, 150, 100, 0};
  ASSERT_EQ(ac_document_set_points(doc, lined, "vertices", lv, 4), AC_OK);
  ASSERT_EQ(ac_document_set_string(doc, lined, "pattern", "ANSI31"), AC_OK);
  const double pl[] = {45, 0, 0, -7.07, 7.07, 0};  // 45° lines 10 mm apart
  ASSERT_EQ(ac_document_set_numbers(doc, lined, "pattern_lines", pl, 6), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_set_colour(doc, lined, "colour", 0x10A030FF), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  frame("draft_hatches");

  EXPECT_GT(around(15, 15, 3, red), 40);  // filled
  EXPECT_GT(around(85, 50, 3, red), 40);
  EXPECT_EQ(around(50, 50, 3, red), 0);  // the island is empty
  EXPECT_TRUE(paper(at(50, 50)));
  // The pattern: green lines with paper between them, none outside the boundary.
  // Anti-aliased hairlines at 45° are pale: count greenish pixels.
  auto greenish = [](Rgb c) { return c.g > c.r + 40 && c.g > c.b + 20; };
  const int g = around(200, 50, 12, greenish), p = around(200, 50, 12, paper);
  EXPECT_GT(g, 50);
  EXPECT_GT(p, 100);
  EXPECT_EQ(around(270, 50, 4, greenish), 0);
  // Picking: an object at the edge of a hatch, or under a dimension's lines, comes before them.
  uint64_t edge = 0, dim = 0;
  ASSERT_EQ(ac_document_begin(doc, "edge"), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc, "line", nullptr, &edge), AC_OK);
  const double from[] = {0, 0}, to[] = {100, 0};
  ASSERT_EQ(ac_document_set_point(doc, edge, "start", from[0], from[1]), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_set_point(doc, edge, "end", to[0], to[1]), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc, "dimension", nullptr, &dim), AC_OK);
  // The height at the right, measured from the bottom left: a line of it runs along the bottom.
  const double dp[] = {0, 0, 0, 0, 100, 0, 130, 50, 0};
  ASSERT_EQ(ac_document_set_points(doc, dim, "points", dp, 3), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_set_number(doc, dim, "rotation", 90), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  frame("draft_hatches_edge");
  const auto pickAt = [&](double x, double y) {
    uint64_t id = 0;
    EXPECT_EQ(ac_viewport_pick(vp, x, y, 4, &id), AC_OK);
    return id;
  };
  EXPECT_EQ(pickAt(50, 0), edge);
  EXPECT_EQ(pickAt(50, 2), edge);   // inside the hatch, near its edge
  EXPECT_EQ(pickAt(50, 6), solid);  // further in
  EXPECT_EQ(pickAt(115, 0), dim);   // past the end of the line
  // Picking: inside the solid fill, not in its island.
  uint64_t picked = 0;
  ASSERT_EQ(ac_viewport_pick(vp, 15, 15, 1, &picked), AC_OK);
  EXPECT_EQ(picked, solid);
  ASSERT_EQ(ac_viewport_pick(vp, 50, 50, 1, &picked), AC_OK);
  EXPECT_EQ(picked, 0u);
}

TEST_F(RenderDraft, PlanSymbols) {
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_begin(doc, "plan"), AC_OK);
  auto wall = [&](double x0, double y0, double x1, double y1, double t) {
    uint64_t id = 0;
    EXPECT_EQ(ac_document_create_entity(doc, "wall", nullptr, &id), AC_OK);
    EXPECT_EQ(ac_document_set_point(doc, id, "start", x0, y0), AC_OK);
    EXPECT_EQ(ac_document_set_point(doc, id, "end", x1, y1), AC_OK);
    EXPECT_EQ(ac_document_set_number(doc, id, "thickness", t), AC_OK);
    return id;
  };
  // The symbols first, without the automatic dimensions (they widen the zoom-to-fit).
  ASSERT_EQ(ac_document_set_bool(doc, AC_ENTITY_DOCUMENT, "auto_dimensions", 0), AC_OK);
  const uint64_t south = wall(0, 0, 8000, 0, 230);
  wall(8000, 0, 8000, 5000, 230);
  const uint64_t north = wall(8000, 5000, 0, 5000, 230);
  wall(0, 5000, 0, 0, 230);
  wall(4000, 0, 4000, 5000, 115);
  uint64_t door = 0, win = 0, room = 0, column = 0;
  ASSERT_EQ(ac_document_create_entity(doc, "opening", nullptr, &door), AC_OK);
  ASSERT_EQ(ac_document_set_ref(doc, door, "wall", south), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, door, "offset", 2000), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc, "opening", nullptr, &win), AC_OK);
  ASSERT_EQ(ac_document_set_ref(doc, win, "wall", north), AC_OK);
  ASSERT_EQ(ac_document_set_string(doc, win, "kind", "window"), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, win, "width", 1800), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, win, "offset", 2000), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc, "room", "Living", &room), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc, room, "label", 2000, 2500), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc, "column", nullptr, &column), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc, column, "centre", 6000, 2500), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  frame("plan_symbols");

  auto grey = [](Rgb c) { return c.r < 215 && c.r > 60 && std::abs(c.r - c.g) < 25 && std::abs(c.g - c.b) < 30; };
  auto inked = [](Rgb c) { return c.r < 200; };
  EXPECT_GT(around(6000, 0, 2, inked), 10);   // the south wall, poché and faces
  EXPECT_TRUE(paper(at(3000, 1200)));        // inside the room, away from the label
  EXPECT_EQ(around(2000, 70, 1, grey), 0);   // the door's opening is cut from the wall (off the axis)
  EXPECT_GT(around(6000, 70, 1, grey), 3);   // the wall's poché beside it
  EXPECT_GT(around(6000, 2500, 2, inked), 10);  // the column
  // The door's swing: ink on the arc's 45° point inside the room (leaf 800 mm, hinge at x 1600).
  const double r = 800, hx = 1600 + 50, hy = 115;
  EXPECT_GT(around(hx + r * std::cos(0.785), hy + r * std::sin(0.785), 3, inked), 0);
  // The internal wall is joined: no face line across the south wall's poché at the T.
  uint64_t picked = 0;
  ASSERT_EQ(ac_viewport_pick(vp, 6000, 0, 50, &picked), AC_OK);
  EXPECT_EQ(picked, south);
  ASSERT_EQ(ac_viewport_pick(vp, 2000, 2400, 200, &picked), AC_OK);
  EXPECT_EQ(picked, room);

  // The automatic dimensions: the chain 1000 mm below the south wall's face (text 2.5 x 100),
  // the overall 625 mm further, and 400 mm more for the walls' thicknesses, whose text goes between
  // the two. Drawn, never picked.
  ASSERT_EQ(ac_document_begin(doc, "dims"), AC_OK);
  ASSERT_EQ(ac_document_set_bool(doc, AC_ENTITY_DOCUMENT, "auto_dimensions", 1), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  ASSERT_EQ(ac_viewport_set_view_2d(vp, 4000, 1500, 32), AC_OK);  // 12.8 m x 9.6 m
  frame("plan_dimensions");
  EXPECT_GT(around(3000, -1115, 1, inked), 0);
  EXPECT_GT(around(3000, -2140, 1, inked), 0);
  EXPECT_EQ(around(3000, -1740, 1, inked), 0);
  EXPECT_TRUE(paper(at(3000, -1400)));
  ASSERT_EQ(ac_viewport_pick(vp, 3000, -1115, 20, &picked), AC_OK);
  EXPECT_EQ(picked, 0u);
  // Switched off, they go.
  ASSERT_EQ(ac_document_begin(doc, "dims"), AC_OK);
  ASSERT_EQ(ac_document_set_bool(doc, AC_ENTITY_DOCUMENT, "auto_dimensions", 0), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  frame();
  EXPECT_EQ(around(3000, -1115, 1, inked), 0);
}

TEST_F(RenderDraft, PlanIn3D) {
  // A 6 m x 4 m room with a door and a window, in the 3D view; then in 2D, where none of it
  // shows as solids.
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 0), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_begin(doc, "plan"), AC_OK);
  auto wall = [&](double x0, double y0, double x1, double y1) {
    uint64_t id = 0;
    EXPECT_EQ(ac_document_create_entity(doc, "wall", nullptr, &id), AC_OK);
    EXPECT_EQ(ac_document_set_point(doc, id, "start", x0, y0), AC_OK);
    EXPECT_EQ(ac_document_set_point(doc, id, "end", x1, y1), AC_OK);
    return id;
  };
  const uint64_t south = wall(0, 0, 6000, 0);
  wall(6000, 0, 6000, 4000);
  wall(6000, 4000, 0, 4000);
  const uint64_t west = wall(0, 4000, 0, 0);
  uint64_t door = 0, win = 0;
  ASSERT_EQ(ac_document_create_entity(doc, "opening", nullptr, &door), AC_OK);
  ASSERT_EQ(ac_document_set_ref(doc, door, "wall", west), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, door, "offset", 2000), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc, "opening", nullptr, &win), AC_OK);
  ASSERT_EQ(ac_document_set_ref(doc, win, "wall", south), AC_OK);
  ASSERT_EQ(ac_document_set_string(doc, win, "kind", "window"), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, win, "width", 2000), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, win, "offset", 3000), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);
  ASSERT_EQ(ac_viewport_fit_all(vp), AC_OK);
  ASSERT_EQ(ac_viewport_orbit(vp, 30.f, 0.f), AC_OK);
  frame("plan_3d");
  auto wallish = [](Rgb c) { return c.r > 150 && c.g > 140 && c.b > 120 && std::abs(c.r - c.b) < 60; };
  auto bluish = [](Rgb c) { return c.b > c.r + 12; };
  int walls = 0, glass = 0;
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      const Rgb c = at2(x, y);
      walls += wallish(c);
      glass += bluish(c);
    }
  }
  EXPECT_GT(walls, int(W * H / 20));
  EXPECT_GT(glass, 50);
  // With the window's layer hidden its hole is left; shown again, so is the glass.
  uint64_t layer = 0;
  ASSERT_EQ(ac_document_begin(doc, "layer"), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc, "layer", "Windows", &layer), AC_OK);
  ASSERT_EQ(ac_document_set_ref(doc, win, "layer", layer), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  const auto pane = [&](Rgb c) { return bluish(c) && c.r > 110; };  // not the edges
  const auto glassWhen = [&](int32_t visible) {
    EXPECT_EQ(ac_document_begin(doc, "hide"), AC_OK);
    EXPECT_EQ(ac_document_set_bool(doc, layer, "visible", visible), AC_OK);
    EXPECT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
    EXPECT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);
    frame(visible ? "plan_3d_shown" : "plan_3d_hidden");
    int n = 0;
    for (uint32_t y = 0; y < H; ++y) {
      for (uint32_t x = 0; x < W; ++x) n += pane(at2(x, y));
    }
    return n;
  };
  const int without = glassWhen(0), with = glassWhen(1);
  EXPECT_GT(with, 200);
  EXPECT_LT(without, with / 2);
  // A wall painted green, and all in the colour of their layer.
  const auto count = [&](const char* name, auto&& is) {
    EXPECT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);
    frame(name);
    int n = 0;
    for (uint32_t y = 0; y < H; ++y) {
      for (uint32_t x = 0; x < W; ++x) n += is(at2(x, y));
    }
    return n;
  };
  const auto greenish = [](Rgb c) { return c.g > c.r + 40 && c.g > c.b + 20; };
  const auto reddish = [](Rgb c) { return c.r > c.g + 60 && c.r > c.b + 60; };
  EXPECT_EQ(count("plan_3d_shown", greenish), 0);
  ASSERT_EQ(ac_document_begin(doc, "paint"), AC_OK);
  ASSERT_EQ(ac_document_set_colour(doc, south, "colour", 0x209050FF), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_set_colour(doc, layer, "colour", 0xD03020FF), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_set_ref(doc, west, "layer", layer), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  EXPECT_GT(count("plan_3d_painted", greenish), 1000);
  EXPECT_EQ(count("plan_3d_painted", reddish), 0);
  ASSERT_EQ(ac_viewport_set_plan_by_layer(vp, 1), AC_OK);
  EXPECT_GT(count("plan_3d_by_layer", reddish), 500);
  EXPECT_GT(count("plan_3d_by_layer", greenish), 1000);
  ASSERT_EQ(ac_viewport_set_plan_by_layer(vp, 0), AC_OK);
  EXPECT_EQ(count("plan_3d_painted", reddish), 0);
  ASSERT_EQ(ac_document_undo(doc), AC_OK);
  // Walking: from the middle of the room, facing +y (the north wall), into it, and turning
  // to face the window.
  ac_walk w{};
  EXPECT_EQ(ac_viewport_walk(vp, 100, 0, 0, 0), AC_ERR_STATE);  // not walking yet
  ASSERT_EQ(ac_viewport_walk_begin(vp), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_get_walk(vp, &w), AC_OK);
  EXPECT_EQ(w.active, 1);
  EXPECT_NEAR(w.x, 3000, 1e-6);
  EXPECT_NEAR(w.y, 2000, 1e-2);
  EXPECT_DOUBLE_EQ(w.z, 1600);
  ASSERT_EQ(ac_viewport_walk(vp, 5000, 0, 0, 0), AC_OK);
  ASSERT_EQ(ac_viewport_get_walk(vp, &w), AC_OK);
  EXPECT_NEAR(w.y, 3885 - 200, 1e-6);  // stopped short of the north wall's face
  ASSERT_EQ(ac_viewport_walk(vp, -1500, 0, 180, 5), AC_OK);
  ASSERT_EQ(ac_viewport_get_walk(vp, &w), AC_OK);
  EXPECT_NEAR(w.yaw_deg, 270, 1e-9);
  EXPECT_NEAR(w.pitch_deg, 5, 1e-9);
  frame("plan_walk");
  int close = 0;  // the room is all round: wall pixels everywhere, glass ahead
  glass = 0;
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      close += wallish(at2(x, y));
      glass += bluish(at2(x, y));
    }
  }
  EXPECT_GT(close, int(W * H / 4));
  EXPECT_GT(glass, 200);
  ASSERT_EQ(ac_viewport_walk_end(vp), AC_OK);
  ASSERT_EQ(ac_viewport_get_walk(vp, &w), AC_OK);
  EXPECT_EQ(w.active, 0);

  // Begun right after going to another floor, before that is loaded: the walk is on the floor
  // that was asked for. Once walking, it stays where it is.
  uint64_t upstairs = 0;
  ASSERT_EQ(ac_plan_copy_floor(doc, 0, "First floor", 0, &upstairs), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);
  ASSERT_EQ(ac_viewport_set_floor(vp, upstairs, 0), AC_OK);
  ASSERT_EQ(ac_viewport_walk_begin(vp), AC_OK);
  ASSERT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);
  ASSERT_EQ(ac_viewport_get_walk(vp, &w), AC_OK);
  EXPECT_GT(w.z, 1600 + 2000);
  ASSERT_EQ(ac_viewport_walk(vp, 100, 0, 0, 0), AC_OK);
  ASSERT_EQ(ac_viewport_set_floor(vp, 0, 0), AC_OK);
  ASSERT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);
  ASSERT_EQ(ac_viewport_get_walk(vp, &w), AC_OK);
  EXPECT_GT(w.z, 1600 + 2000);
  ASSERT_EQ(ac_viewport_walk_end(vp), AC_OK);

  // In 2D the solids leave: only the drawing (lines on paper) is there.
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_fit_all(vp), AC_OK);
  frame("plan_3d_then_2d");
  EXPECT_TRUE(paper(at(3000, 2000)));
}

TEST(RenderDraftPatterns, EveryNamedPattern) {
  if (std::getenv("AIOCAD_SKIP_RENDER_TESTS")) GTEST_SKIP() << "AIOCAD_SKIP_RENDER_TESTS set";
  // The pattern library (LibreCAD's tiles as line families), one square each, saved for review.
  const char* names[] = {"ANSI31", "ANSI37",   "BRICK",    "AR-B816", "AR-BRSTD", "CONCRETE", "EARTH",
                         "SAND",   "GRASS",    "SQUARE",   "CROSS",   "HEX",      "HONEYCOMB", "AR-PARQ1",
                         "AR-HBONE", "DOLMIT", "CLAY",     "ANGLE",   "BOX"};
  ac_viewport_desc d{};
  d.width = 1000;
  d.height = 800;
  ac_viewport* vp = nullptr;
  ASSERT_EQ(ac_viewport_create(&d, &vp), AC_OK) << ac_last_error();
  ac_document* doc = nullptr;
  ASSERT_EQ(ac_document_create(&doc), AC_OK);
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
  ASSERT_EQ(ac_document_begin(doc, "patterns"), AC_OK);
  const double s = 300, gap = 60;
  int k = 0;
  for (const char* n : names) {
    const double x = (k % 5) * (s + gap), y = -(k / 5) * (s + gap);
    uint64_t h = 0;
    ASSERT_EQ(ac_document_create_entity(doc, "hatch", nullptr, &h), AC_OK);
    const double v[] = {x, y, 0, x + s, y, 0, x + s, y + s, 0, x, y + s, 0};
    ASSERT_EQ(ac_document_set_points(doc, h, "vertices", v, 4), AC_OK);
    ASSERT_EQ(ac_document_set_string(doc, h, "pattern", n), AC_OK) << n;
    const std::string name = n;
    const bool ansi = name.rfind("ANSI", 0) == 0, dense = name == "SAND" || name == "HONEYCOMB";
    ASSERT_EQ(ac_document_set_number(doc, h, "scale", ansi ? 6 : dense ? 2 : 1), AC_OK);
    ASSERT_EQ(ac_document_set_colour(doc, h, "colour", 0x000000FF), AC_OK);
    ++k;
  }
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);
  ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK);
  std::vector<uint8_t> img(size_t(d.width) * d.height * 4);
  uint32_t w = 0, hh = 0;
  ASSERT_EQ(ac_viewport_copy_rgba(vp, img.data(), img.size(), &w, &hh), AC_OK);
  const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/hatch_patterns.ppm";
  if (FILE* f = std::fopen(path.c_str(), "wb")) {
    std::fprintf(f, "P6\n%u %u\n255\n", w, hh);
    for (size_t i = 0; i < size_t(w) * hh; ++i) std::fwrite(&img[i * 4], 1, 3, f);
    std::fclose(f);
  }
  ac_view_2d view{};
  ASSERT_EQ(ac_viewport_get_view_2d(vp, &view), AC_OK);
  // Every square has ink and paper: patterned, not tinted.
  for (int i = 0; i < k; ++i) {
    const double cx = (i % 5) * (s + gap) + s / 2, cy = -(i / 5) * (s + gap) + s / 2;
    int ink = 0, paper = 0;
    for (int dy = -30; dy <= 30; ++dy) {
      for (int dx = -30; dx <= 30; ++dx) {
        const int px = int((cx - view.cx) / view.mm_per_pixel + w / 2.0) + dx;
        const int py = int(hh / 2.0 - (cy - view.cy) / view.mm_per_pixel) + dy;
        const uint8_t* p = &img[(size_t(py) * w + size_t(px)) * 4];
        (p[0] < 140 ? ink : paper) += p[0] < 140 || p[0] > 200;
      }
    }
    EXPECT_GT(ink, 20) << names[i];
    EXPECT_GT(paper, 300) << names[i];
  }
  ac_viewport_destroy(vp);
  ac_document_destroy(doc);
}
