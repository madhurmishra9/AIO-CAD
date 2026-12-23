// SPDX-License-Identifier: GPL-3.0-or-later
// The viewport follows a document (M1 step 5): colours, layer visibility, undo, edits, removal.
#include <gtest/gtest.h>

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

  uint64_t box(double x, uint32_t rgba, uint64_t layer = 0) {
    uint64_t id = 0;
    EXPECT_EQ(ac_document_create_entity(doc, "box", nullptr, &id), AC_OK);
    EXPECT_EQ(ac_document_set_number(doc, id, "x", x), AC_OK);
    EXPECT_EQ(ac_document_set_colour(doc, id, "colour", rgba), AC_OK);
    if (layer) EXPECT_EQ(ac_document_set_ref(doc, id, "layer", layer), AC_OK);
    return id;
  }

  ac_viewport* vp = nullptr;
  ac_document* doc = nullptr;
};

}  // namespace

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
  ASSERT_EQ(ac_document_set_number(doc, green, "height", 120), AC_OK);
  ASSERT_EQ(ac_document_set_colour(doc, red, "colour", 0), AC_OK);  // by layer: the default blue
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  c = frame("document_edited");
  EXPECT_EQ(c.red, 0);
  EXPECT_GT(c.green, 500);

  ASSERT_EQ(ac_document_begin(doc, "remove"), AC_OK);
  ASSERT_EQ(ac_document_remove_entity(doc, green), AC_OK);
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
    const uint64_t id = box(200.0 * (i % 4), 0x20A040FF);
    EXPECT_EQ(ac_document_set_number(doc, id, "y", 150.0 * (i / 4)), AC_OK);
  }
  ASSERT_EQ(ac_document_commit(doc), AC_OK);
  ASSERT_EQ(ac_viewport_set_document(vp, doc), AC_OK);
  ac_document_destroy(doc);  // the viewport keeps the document alive
  doc = nullptr;
  const Counts c = frame("document_many");
  EXPECT_GT(c.green, 4000);  // framed: the whole grid fills the view
}

// Run by ctest with VK_ICD_FILENAMES/VK_DRIVER_FILES pointing nowhere (Linux): the viewport must
// fail with an error instead of Filament aborting the process (KNOWN_GAPS G13).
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
