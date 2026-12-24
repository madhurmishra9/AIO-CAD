// SPDX-License-Identifier: GPL-3.0-or-later
// The viewport follows a document (M1 step 5): colours, layer visibility, undo, edits, removal.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "aiocad_core.h"

namespace {

constexpr uint32_t W = 320, H = 240;

struct Counts {
  int red = 0, green = 0;
};

Counts classify(const std::vector<uint8_t>& img) {
  Counts c;
  for (size_t i = 0; i < size_t(W) * H; ++i) {
    const int r = img[i * 4], g = img[i * 4 + 1], b = img[i * 4 + 2];
    if (r > g + 40 && r > b + 40) ++c.red;
    if (g > r + 30 && g > b + 20) ++c.green;
  }
  return c;
}

class RenderDocument : public ::testing::Test {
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

  Counts frame(const char* name = nullptr) {
    EXPECT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK) << ac_last_error();
    EXPECT_EQ(ac_viewport_render_sync(vp), AC_OK) << ac_last_error();
    std::vector<uint8_t> img(size_t(W) * H * 4);
    uint32_t w = 0, h = 0;
    EXPECT_EQ(ac_viewport_copy_rgba(vp, img.data(), img.size(), &w, &h), AC_OK);
    if (name) {
      const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/" + name + ".ppm";
      if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fprintf(f, "P6\n%u %u\n255\n", W, H);
        for (size_t i = 0; i < size_t(W) * H; ++i) std::fwrite(&img[i * 4], 1, 3, f);
        std::fclose(f);
      }
    }
    return classify(img);
  }

  uint64_t box(double x, uint32_t rgba, uint64_t layer = 0, double y = 0) {
    uint64_t id = 0;
    EXPECT_EQ(ac_document_add_box(doc, x, y, 0, 120, 80, 40, nullptr, &id), AC_OK) << ac_last_error();
    EXPECT_EQ(ac_document_set_colour(doc, id, "colour", rgba), AC_OK);
    if (layer) EXPECT_EQ(ac_document_set_ref(doc, id, "layer", layer), AC_OK);
    return id;
  }

  ac_viewport* vp = nullptr;
  ac_document* doc = nullptr;
};

}  // namespace

TEST_F(RenderDocument, APictureOfTheView) {
  ASSERT_EQ(ac_document_begin(doc, "box"), AC_OK);
  uint64_t id = 0;
  ASSERT_EQ(ac_document_create_entity(doc, "layer", "Red", &id), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  uint64_t body = 0;
  ASSERT_EQ(ac_document_add_box(doc, 0, 0, 0, 60, 40, 30, "Box", &body), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
  ASSERT_EQ(ac_viewport_fit_all(vp), AC_OK);
  frame();
  std::vector<uint8_t> shown(size_t(W) * H * 4);
  uint32_t w = 0, h = 0;
  ASSERT_EQ(ac_viewport_copy_rgba(vp, shown.data(), shown.size(), &w, &h), AC_OK);
  const uint64_t frames = ac_viewport_frame_count(vp);
  for (int again = 0; again < 3; ++again) {
    ac_bytes* rgba = nullptr;
    ASSERT_EQ(ac_viewport_picture(vp, &rgba, &w, &h), AC_OK) << ac_last_error();
    EXPECT_EQ(w, W);
    EXPECT_EQ(h, H);
    ASSERT_EQ(ac_bytes_size(rgba), shown.size());
    // What the screen shows, but for the dithering, which is new in each frame and moves some edge pixels.
    size_t other = 0;
    for (size_t i = 0; i < shown.size(); ++i) other += std::abs(int(shown[i]) - int(ac_bytes_data(rgba)[i])) > 3;
    EXPECT_LT(other, shown.size() / 500);
    ac_job* job = nullptr;
    ASSERT_EQ(ac_job_encode_png(rgba, w, h, nullptr, nullptr, &job), AC_OK) << ac_last_error();
    ac_bytes_destroy(rgba);
    ASSERT_EQ(ac_job_wait(job, 20000), AC_OK);
    ac_bytes* png = nullptr;
    uint64_t token = 0;
    ASSERT_EQ(ac_job_take_bytes(job, &png, &token), AC_OK) << ac_last_error();
    EXPECT_EQ(ac_bytes_data(png)[1], 'P');
    ac_bytes_destroy(png);
    ac_job_destroy(job);
  }
  frame();  // the view goes on
  EXPECT_GT(ac_viewport_frame_count(vp), frames);
}

TEST_F(RenderDocument, FollowsEditsLayersAndUndo) {
  // An empty document: nothing but background.
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK) << ac_last_error();
  Counts c = frame();
  EXPECT_EQ(c.red, 0);
  EXPECT_EQ(c.green, 0);

  ASSERT_EQ(ac_document_begin(doc, "two boxes"), AC_OK);
  uint64_t layer = 0;
  ASSERT_EQ(ac_document_create_entity(doc, "layer", "Second", &layer), AC_OK);
  const uint64_t red = box(0, 0xD03020FF);
  const uint64_t green = box(200, 0x20A040FF, layer);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  c = frame("document_two_boxes");  // framed by itself: the scene was empty before
  EXPECT_GT(c.red, 500);
  EXPECT_GT(c.green, 500);

  // Hide the green box's layer: restyle only, no remesh.
  ASSERT_EQ(ac_document_begin(doc, "hide"), AC_OK);
  ASSERT_EQ(ac_document_set_bool(doc, layer, "visible", 0), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  c = frame("document_layer_hidden");
  EXPECT_GT(c.red, 500);
  EXPECT_EQ(c.green, 0);

  ASSERT_EQ(ac_document_undo(doc), AC_OK);
  c = frame();
  EXPECT_GT(c.green, 500);
  ASSERT_EQ(ac_viewport_fit_all(vp), AC_OK);  // explicit zoom to fit keeps both in view
  c = frame();
  EXPECT_GT(c.red, 500);
  EXPECT_GT(c.green, 500);

  // Reshape (remesh) and recolour by layer.
  ASSERT_EQ(ac_document_begin(doc, "resize"), AC_OK);
  uint64_t steps[4] = {};
  size_t n = 0;
  ASSERT_EQ(ac_document_steps(doc, steps, 4, &n), AC_OK);
  ASSERT_EQ(n, 4u);  // sketch, extrude, sketch, extrude
  ASSERT_EQ(ac_document_set_number(doc, steps[3], "length", 120), AC_OK);
  ASSERT_EQ(ac_document_set_colour(doc, red, "colour", 0), AC_OK);  // by layer: the default blue
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  c = frame("document_edited");
  EXPECT_EQ(c.red, 0);
  EXPECT_GT(c.green, 500);

  ASSERT_EQ(ac_document_begin(doc, "remove"), AC_OK);
  ASSERT_EQ(ac_document_remove_step(doc, steps[2]), AC_OK) << ac_last_error();
  EXPECT_EQ(ac_document_exists(doc, green), 0);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  c = frame();
  EXPECT_EQ(c.green, 0);

  // Detach: the scene clears; later edits don't reach the viewport.
  ASSERT_EQ(ac_viewport_set_document(vp, nullptr), AC_OK);
  ASSERT_EQ(ac_document_undo(doc), AC_OK);
  c = frame();
  EXPECT_EQ(c.green, 0);
  EXPECT_EQ(c.red, 0);
}

TEST_F(RenderDocument, LoadedDocumentIsFramedAndDocumentMayGoFirst) {
  ASSERT_EQ(ac_document_begin(doc, "many"), AC_OK);
  for (int i = 0; i < 16; ++i) {
    box(200.0 * (i % 4), 0x20A040FF, 0, 150.0 * (i / 4));
  }
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
  ac_document_destroy(doc);  // the viewport keeps the document alive
  doc = nullptr;
  const Counts c = frame("document_many");
  EXPECT_GT(c.green, 4000);  // framed: the whole grid fills the view
}

TEST_F(RenderDocument, PicksAndHighlightsIn3D) {
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
  ASSERT_EQ(ac_document_begin(doc, "box"), AC_OK);
  const uint64_t body = box(0, 0x20A040FF);
  uint64_t steps[2] = {};
  size_t n = 0;
  ASSERT_EQ(ac_document_steps(doc, steps, 2, &n), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  frame();
  ASSERT_EQ(ac_viewport_look_from(vp, -90, 90), AC_OK);  // from above, +Y up
  const Counts plain = frame("part_top");
  ac_camera c{};
  ASSERT_EQ(ac_viewport_get_camera(vp, &c), AC_OK);
  EXPECT_NEAR(c.forward[2], -1, 1e-9);
  EXPECT_NEAR(c.right[0], 1, 1e-9);
  const auto pixel = [&](double x, double y, double z) {
    const double d[3] = {x - c.eye[0], y - c.eye[1], z - c.eye[2]};
    const auto dot = [&](const double* a) { return d[0] * a[0] + d[1] * a[1] + d[2] * a[2]; };
    const double w = c.pixels_per_unit / dot(c.forward);
    return std::pair(c.width / 2 + dot(c.right) * w, c.height / 2 - dot(c.up) * w);
  };
  const auto pick = [&](std::pair<double, double> at, double tolerance) {
    size_t len = 0;
    EXPECT_EQ(ac_viewport_pick_3d(vp, at.first, at.second, tolerance, nullptr, 0, &len), AC_OK) << ac_last_error();
    std::string s(len + 1, '\0');
    EXPECT_EQ(ac_viewport_pick_3d(vp, at.first, at.second, tolerance, s.data(), s.size(), &len), AC_OK);
    s.resize(len);
    return s;
  };
  const auto refOf = [](const std::string& hits) {  // the first hit's, as a list
    const size_t a = hits.find("{\"ref\":") + 7, b = hits.find(",\"owner\"");
    return "[" + hits.substr(a, b - a) + "]";
  };
  // Its top, and then its bottom behind that.
  const std::string top = pick(pixel(60, 40, 40), 4);
  const std::string extrude = std::to_string(steps[1]);
  EXPECT_LT(top.find("\"" + extrude + "/end\""), top.find("\"" + extrude + "/start\"")) << top;
  EXPECT_NE(top.find("\"owner\":" + std::to_string(body)), std::string::npos) << top;
  // An edge of it, two pixels beside.
  auto beside = pixel(120, 40, 40);
  beside.first += 2;
  const std::string edge = pick(beside, 5);
  EXPECT_NE(refOf(edge).find("\"kind\":\"edge\""), std::string::npos) << edge;
  EXPECT_EQ(pick({3, 3}, 4), "[]");

  // Highlights are orange: the whole top, or the edge alone.
  std::pair<double, double> middle;
  const auto orange = [&](const char* name) {
    frame(name);
    std::vector<uint8_t> img(size_t(W) * H * 4);
    uint32_t w = 0, h = 0;
    EXPECT_EQ(ac_viewport_copy_rgba(vp, img.data(), img.size(), &w, &h), AC_OK);
    int count = 0;
    middle = {0, 0};
    for (size_t i = 0; i < size_t(W) * H; ++i) {
      if (!(img[i * 4] > img[i * 4 + 2] + 60 && img[i * 4] > 110)) continue;
      ++count;
      middle.first += double(i % W) + 0.5;
      middle.second += double(i / W) + 0.5;
    }
    if (count) middle.first /= count, middle.second /= count;
    return count;
  };
  EXPECT_GT(plain.green, 10000);
  EXPECT_EQ(orange(nullptr), 0);
  ASSERT_EQ(ac_viewport_set_shapes(vp, refOf(top).c_str(), nullptr), AC_OK) << ac_last_error();
  const int face = orange("part_face_selected");
  EXPECT_GT(face, 10000);
  const std::string whole = R"([{"kind":"body","of":)" + std::to_string(body) + R"(,"name":"","around":"","hint":[]}])";
  ASSERT_EQ(ac_viewport_set_shapes(vp, whole.c_str(), nullptr), AC_OK) << ac_last_error();
  EXPECT_GE(orange("part_body_selected"), face);
  ASSERT_EQ(ac_viewport_set_shapes(vp, refOf(edge).c_str(), nullptr), AC_OK);
  const int line = orange("part_edge_selected");
  EXPECT_GT(line, 200);
  EXPECT_LT(line, 1500);
  // What is drawn is where the camera says.
  EXPECT_NEAR(middle.first, pixel(120, 40, 40).first, 1);
  EXPECT_NEAR(middle.second, pixel(120, 40, 40).second, 1);
  // It stays on the edge when a rebuild moves that.
  ASSERT_EQ(ac_document_begin(doc, "higher"), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, steps[1], "length", 80), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  EXPECT_GT(orange("part_edge_followed"), 200);
  ASSERT_EQ(ac_viewport_set_shapes(vp, nullptr, nullptr), AC_OK);
  EXPECT_EQ(orange(nullptr), 0);

  // Out of date solids fade.
  const int before = frame().green;
  ASSERT_EQ(ac_viewport_set_dimmed(vp, 1), AC_OK);
  EXPECT_LT(frame("part_dimmed").green, before / 2);
  ASSERT_EQ(ac_viewport_set_dimmed(vp, 0), AC_OK);
  EXPECT_NEAR(frame().green, before, 10);  // dithering moves the odd pixel over the threshold

  // Also from the side.
  ASSERT_EQ(ac_viewport_set_shapes(vp, refOf(edge).c_str(), nullptr), AC_OK);
  ASSERT_EQ(ac_viewport_look_from(vp, 20, 35), AC_OK);
  EXPECT_GT(orange("part_edge_side"), 200);
  ASSERT_EQ(ac_viewport_get_camera(vp, &c), AC_OK);
  EXPECT_NEAR(middle.first, (pixel(120, 0, 80).first + pixel(120, 80, 80).first) / 2, 1);
  EXPECT_NEAR(middle.second, (pixel(120, 0, 80).second + pixel(120, 80, 80).second) / 2, 1);
  ASSERT_EQ(ac_viewport_set_shapes(vp, nullptr, nullptr), AC_OK);

  // The sketch shows when it is visible, and its outline and area can be picked.
  ASSERT_EQ(ac_document_begin(doc, "sketch only"), AC_OK);
  ASSERT_EQ(ac_document_set_bool(doc, steps[0], "visible", 1), AC_OK);
  ASSERT_EQ(ac_document_set_bool(doc, body, "visible", 0), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  ASSERT_EQ(ac_viewport_orbit(vp, 30, -50), AC_OK);
  EXPECT_EQ(frame("part_sketch").green, 0);
  ASSERT_EQ(ac_viewport_get_camera(vp, &c), AC_OK);
  const std::string area = pick(pixel(60, 40, 0), 4);
  EXPECT_NE(refOf(area).find("\"kind\":\"area\""), std::string::npos) << area;
  EXPECT_NE(refOf(pick(pixel(60, 0, 0), 4)).find("\"curve\""), std::string::npos);
}

// Run by ctest with VK_ICD_FILENAMES/VK_DRIVER_FILES pointing nowhere (Linux): the viewport must
// fail with an error instead of Filament aborting the process (KNOWN_GAPS G13).
TEST_F(RenderDocument, ShowsAnAssembly) {
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
  ASSERT_EQ(ac_document_begin(doc, "tower"), AC_OK);
  const uint64_t body = box(0, 0x20A040FF);
  uint64_t all = 0, parts[2] = {};
  ASSERT_EQ(ac_document_create_entity(doc, "assembly", "Tower", &all), AC_OK);
  for (int k = 0; k < 2; ++k) {
    ASSERT_EQ(ac_document_create_entity(doc, "instance", nullptr, &parts[k]), AC_OK);
    ASSERT_EQ(ac_document_set_ref(doc, parts[k], "owner", all), AC_OK);
    ASSERT_EQ(ac_document_set_ref(doc, parts[k], "body", body), AC_OK);
    const double place[7] = {2000.0 + 200 * k, 0, 0, 0, 0, 0, 1};
    ASSERT_EQ(ac_document_set_numbers(doc, parts[k], "place", place, 7), AC_OK);
  }
  ASSERT_EQ(ac_document_set_colour(doc, parts[1], "colour", 0xD03020FF), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  Counts c = frame();
  EXPECT_GT(c.green, 500);
  EXPECT_EQ(c.red, 0);
  // Its parts, far away from the body, are framed; one has the body's colour, one its own.
  ASSERT_EQ(ac_viewport_set_assembly(vp, all), AC_OK);
  c = frame("assembly");
  EXPECT_GT(c.green, 500);
  EXPECT_GT(c.red, 500);
  size_t len = 0;
  char hits[4096];
  ASSERT_EQ(ac_viewport_look_from(vp, -90, 90), AC_OK);
  frame();
  ASSERT_EQ(ac_viewport_pick_3d(vp, W * 0.8, H / 2.0, 1, hits, sizeof hits, &len), AC_OK);
  EXPECT_NE(std::string(hits, len).find("\"owner\":" + std::to_string(parts[1])), std::string::npos) << std::string(hits, len);
  ASSERT_EQ(ac_document_begin(doc, "hide"), AC_OK);
  ASSERT_EQ(ac_document_set_bool(doc, parts[1], "visible", 0), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  EXPECT_EQ(frame().red, 0);
  ASSERT_EQ(ac_viewport_set_assembly(vp, 0), AC_OK);
  c = frame();
  EXPECT_GT(c.green, 500);
  EXPECT_EQ(c.red, 0);
}

TEST_F(RenderDocument, ShowsASketchWithTheSolidBehind) {
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
  ASSERT_EQ(ac_document_begin(doc, "box"), AC_OK);
  const uint64_t body = box(10, 0x20A040FF);
  // In the drawing, where the sketch's view mustn't show it.
  const auto make = [&](const char* type) {
    uint64_t id = 0;
    EXPECT_EQ(ac_document_create_entity(doc, type, nullptr, &id), AC_OK) << ac_last_error();
    return id;
  };
  const uint64_t other = make("circle");
  ASSERT_EQ(ac_document_set_point(doc, other, "centre", 40, 20), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, other, "radius", 5), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();
  frame();

  // A sketch on the box's right side: its x runs along y, its y is up, from the corner nearest
  // the origin.
  ASSERT_EQ(ac_viewport_look_from(vp, 0, 0), AC_OK);
  frame();
  ac_camera c{};
  ASSERT_EQ(ac_viewport_get_camera(vp, &c), AC_OK);
  EXPECT_EQ(c.parallel, 0u);
  const auto pick = [&](double x, double y, double tolerance) {
    size_t len = 0;
    EXPECT_EQ(ac_viewport_pick_3d(vp, x, y, tolerance, nullptr, 0, &len), AC_OK) << ac_last_error();
    std::string s(len + 1, '\0');
    EXPECT_EQ(ac_viewport_pick_3d(vp, x, y, tolerance, s.data(), s.size(), &len), AC_OK);
    s.resize(len);
    return s;
  };
  const auto refOf = [](const std::string& hits) {
    const size_t a = hits.find("{\"ref\":") + 7, b = hits.find(",\"owner\"");
    return "[" + hits.substr(a, b - a) + "]";
  };
  const std::string side = refOf(pick(W / 2.0, H / 2.0, 0));
  ASSERT_EQ(ac_document_begin(doc, "sketch"), AC_OK);
  const uint64_t sketch = make("sketch");
  ASSERT_EQ(ac_document_set_string(doc, sketch, "plane", "face"), AC_OK);
  ASSERT_EQ(ac_document_set_shapes(doc, sketch, "face", side.c_str()), AC_OK) << ac_last_error();
  const uint64_t circle = make("circle");
  ASSERT_EQ(ac_document_set_ref(doc, circle, "owner", sketch), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc, circle, "centre", 60, 20), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc, circle, "radius", 12), AC_OK);
  ASSERT_EQ(ac_document_set_colour(doc, circle, "colour", 0xFF0000FF), AC_OK);
  ASSERT_EQ(ac_document_commit(doc), AC_OK) << ac_last_error();

  // Seen in 3D, green all over; behind its sketch, faded, and the circle on top.
  const int solid = frame("sketch_3d").green;
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 1), AC_OK);
  ASSERT_EQ(ac_viewport_set_view_2d(vp, 50, 25, 0.75), AC_OK);
  EXPECT_EQ(frame("sketch_drawing").green, 0);  // the drawing: no solids there
  ASSERT_EQ(ac_viewport_set_sketch(vp, sketch), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);  // and frames it
  const Counts on = frame("sketch_on_face");
  EXPECT_GT(solid, 5000);
  EXPECT_LT(on.green, solid / 4);
  EXPECT_GT(on.red, 150);
  ac_view_2d v{};
  ASSERT_EQ(ac_viewport_get_view_2d(vp, &v), AC_OK);
  EXPECT_NEAR(v.cx, 40, 1e-3);  // the face is 80 x 40
  EXPECT_NEAR(v.cy, 20, 1e-3);
  // It stays framed in a view that gets another size, until it is moved.
  const auto sized = [&](uint32_t h) {
    EXPECT_EQ(ac_viewport_resize(vp, W, h), AC_OK);
    EXPECT_EQ(ac_viewport_wait_idle(vp, 20000), AC_OK);
    ac_view_2d now{};
    EXPECT_EQ(ac_viewport_get_view_2d(vp, &now), AC_OK);
    EXPECT_EQ(now.height, h);
    return now;
  };
  const ac_view_2d low = sized(H / 4);
  EXPECT_NEAR(low.cy, 20, 1e-3);
  EXPECT_LE(40, low.mm_per_pixel * low.height);
  EXPECT_NEAR(sized(H).mm_per_pixel, v.mm_per_pixel, 1e-9);
  ASSERT_EQ(ac_viewport_pan(vp, 30, 0), AC_OK);
  const double moved = sized(H / 4).cx;
  EXPECT_LT(moved, 39);
  EXPECT_NEAR(sized(H).cx, moved, 1e-9);
  ASSERT_EQ(ac_viewport_set_view_2d(vp, v.cx, v.cy, v.mm_per_pixel), AC_OK);
  const auto pixel = [&](double x, double y) {
    return std::pair(W / 2.0 + (x - v.cx) / v.mm_per_pixel, H / 2.0 - (y - v.cy) / v.mm_per_pixel);
  };
  // Its curve can be picked, the drawing's can't.
  uint64_t hit = 0;
  ASSERT_EQ(ac_viewport_pick(vp, 72, 20, 1, &hit), AC_OK);
  EXPECT_EQ(hit, circle);
  ASSERT_EQ(ac_viewport_pick(vp, 45, 20, 1, &hit), AC_OK);
  EXPECT_EQ(hit, 0u);

  // Its origin can be snapped to; in the drawing there is none.
  ac_snap snap{};
  ASSERT_EQ(ac_viewport_snap(vp, 0.5, -0.5, 2, AC_SNAP_ENDPOINT, 0, 0, 0, 10, &snap), AC_OK);
  EXPECT_EQ(snap.kind, uint32_t(AC_SNAP_ENDPOINT));
  EXPECT_EQ(snap.id, sketch);
  EXPECT_EQ(snap.x, 0);

  // The camera is the view's, so faces and edges behind the sketch are where they show.
  ASSERT_EQ(ac_viewport_get_camera(vp, &c), AC_OK);
  EXPECT_EQ(c.parallel, 1u);
  EXPECT_NEAR(c.forward[0], -1, 1e-9);
  EXPECT_NEAR(c.up[2], 1, 1e-9);
  const auto top = pixel(20, 40);
  const std::string edge = refOf(pick(top.first, top.second - 2, 5));
  EXPECT_NE(edge.find("\"edge\""), std::string::npos) << edge;
  // What it is.
  const auto describe = [&](const std::string& list) {
    char buf[400];
    size_t len = 0;
    const std::string one = list.substr(1, list.size() - 2);
    EXPECT_EQ(ac_part_describe(doc, one.c_str(), buf, sizeof buf, &len), AC_OK) << ac_last_error();
    return std::string(buf);
  };
  EXPECT_NE(describe(edge).find("\"type\":\"line\""), std::string::npos);
  EXPECT_NE(describe(side).find("\"type\":\"plane\""), std::string::npos);
  EXPECT_EQ(ac_part_describe(doc, "nonsense", nullptr, 0, nullptr), AC_ERR_INVALID_ARGUMENT);
  // Highlighted, it is a line of orange along the top, and the camera agrees with the picture.
  ASSERT_EQ(ac_viewport_set_shapes(vp, edge.c_str(), nullptr), AC_OK);
  frame("sketch_edge");
  std::vector<uint8_t> img(size_t(W) * H * 4);
  uint32_t w = 0, h = 0;
  ASSERT_EQ(ac_viewport_copy_rgba(vp, img.data(), img.size(), &w, &h), AC_OK);
  double row = 0;
  int count = 0;
  for (size_t i = 0; i < size_t(W) * H; ++i) {
    if (!(img[i * 4] > img[i * 4 + 2] + 60 && img[i * 4 + 1] > img[i * 4 + 2] + 20 && img[i * 4] > 150)) continue;
    row += double(i / W) + 0.5;
    ++count;
  }
  ASSERT_GT(count, 200);
  EXPECT_NEAR(row / count, top.second, 1);
  ASSERT_EQ(ac_viewport_set_shapes(vp, nullptr, nullptr), AC_OK);

  // Projected, it is a curve of the sketch, once.
  uint64_t made = 0;
  size_t n = 0;
  ASSERT_EQ(ac_document_project(doc, sketch, edge.c_str(), &made, 1, &n), AC_OK) << ac_last_error();
  ASSERT_EQ(n, 1u);
  frame();
  ASSERT_EQ(ac_viewport_pick(vp, 20, 40, 1, &hit), AC_OK);
  EXPECT_EQ(hit, made);
  ASSERT_EQ(ac_document_project(doc, sketch, edge.c_str(), nullptr, 0, &n), AC_OK);
  EXPECT_EQ(n, 0u);

  // Back to the drawing, where it was.
  ASSERT_EQ(ac_viewport_set_sketch(vp, 0), AC_OK);
  EXPECT_EQ(frame().red, 0);
  ASSERT_EQ(ac_viewport_get_view_2d(vp, &v), AC_OK);
  EXPECT_NEAR(v.cx, 50, 1e-9);
  EXPECT_NEAR(v.cy, 25, 1e-9);
  EXPECT_NEAR(v.mm_per_pixel, 0.75, 1e-9);
  ASSERT_EQ(ac_viewport_pick(vp, 45, 20, 1, &hit), AC_OK);
  EXPECT_EQ(hit, other);
  ASSERT_EQ(ac_viewport_set_mode_2d(vp, 0), AC_OK);
  EXPECT_GT(frame().green, 5000);  // and the solid isn't faded any more
  (void)body;
}

TEST(NoVulkan, ViewportFailsSoftly) {
  if (!std::getenv("AIOCAD_EXPECT_NO_VULKAN")) GTEST_SKIP() << "only in the no-Vulkan ctest";
  ac_viewport_desc d{};
  d.width = 64;
  d.height = 64;
  ac_viewport* vp = nullptr;
  EXPECT_EQ(ac_viewport_create(&d, &vp), AC_ERR_RENDER);
  EXPECT_EQ(vp, nullptr);
  EXPECT_NE(std::string(ac_last_error()).find("unavailable"), std::string::npos) << ac_last_error();
  d.backend = AC_BACKEND_VULKAN;
  EXPECT_EQ(ac_viewport_create(&d, &vp), AC_ERR_RENDER);
}
