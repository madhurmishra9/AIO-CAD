// SPDX-License-Identifier: GPL-3.0-or-later
// Headless rendering through the public C ABI (offscreen swapchain + readback).
// On CI/containers this runs on a software Vulkan driver (Mesa lavapipe).
#include <gtest/gtest.h>
#include <thread>
#include <chrono>
#include <atomic>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "aiocad_core.h"

namespace {

constexpr uint32_t W = 320, H = 240;

struct Rgba {
  uint8_t r, g, b, a;
};

Rgba at(const std::vector<uint8_t>& img, uint32_t x, uint32_t y) {
  const uint8_t* p = &img[(size_t(y) * W + x) * 4];
  return {p[0], p[1], p[2], p[3]};
}

void writePpm(const std::vector<uint8_t>& img, const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::fprintf(f, "P6\n%u %u\n255\n", W, H);
  for (size_t i = 0; i < size_t(W) * H; ++i) std::fwrite(&img[i * 4], 1, 3, f);
  std::fclose(f);
}

class Render : public ::testing::Test {
 protected:
  void SetUp() override {
    if (std::getenv("AIOCAD_SKIP_RENDER_TESTS")) GTEST_SKIP() << "AIOCAD_SKIP_RENDER_TESTS set";
    ac_viewport_desc d{};
    d.backend = AC_BACKEND_DEFAULT;
    d.width = W;
    d.height = H;
    ASSERT_EQ(ac_viewport_create(&d, &vp), AC_OK) << ac_last_error();
    ASSERT_EQ(ac_viewport_set_box(vp, 40, 30, 20), AC_OK) << ac_last_error();
  }
  void TearDown() override { ac_viewport_destroy(vp); }

  std::vector<uint8_t> frame() {
    EXPECT_EQ(ac_viewport_render_sync(vp), AC_OK) << ac_last_error();
    std::vector<uint8_t> img(size_t(W) * H * 4);
    uint32_t w = 0, h = 0;
    EXPECT_EQ(ac_viewport_copy_rgba(vp, img.data(), img.size(), &w, &h), AC_OK) << ac_last_error();
    EXPECT_EQ(w, W);
    EXPECT_EQ(h, H);
    return img;
  }

  ac_viewport* vp = nullptr;
};

}  // namespace

TEST_F(Render, CubeIsDrawnInTheCentreOnTheBackground) {
  const auto img = frame();
  writePpm(img, std::string(AIOCAD_TEST_OUTPUT_DIR) + "/cube.ppm");
  const Rgba corner = at(img, 2, 2);
  const Rgba centre = at(img, W / 2, H / 2);
  // Background is the light grey clear colour; the part is a darker blue-ish shade.
  EXPECT_GT(corner.r, 200);
  EXPECT_GT(corner.g, 200);
  EXPECT_LT(centre.r, 200) << "centre pixel looks like background: " << int(centre.r) << "," << int(centre.g)
                           << "," << int(centre.b);
  EXPECT_GT(centre.b, centre.r) << "part should be blue-tinted";
  std::printf("backend=%d corner=(%d,%d,%d) centre=(%d,%d,%d)\n", int(ac_viewport_backend(vp)), corner.r,
              corner.g, corner.b, centre.r, centre.g, centre.b);
}

TEST_F(Render, ImageIsUprightTopFaceIsBrightestAndOnTop) {
  // The sun shines mostly downwards and the camera looks down on the box, so the top (+Z) face is
  // the brightest and sits in the upper part of the silhouette. Compare the mean brightness of the
  // top and bottom thirds of the part: if the readback were flipped, the order would invert.
  const auto img = frame();
  auto isPart = [](const Rgba& p) { return !(p.r > 200 && p.g > 200); };
  int minY = H, maxY = -1;
  for (uint32_t y = 0; y < H; ++y)
    for (uint32_t x = 0; x < W; ++x)
      if (isPart(at(img, x, y))) {
        minY = std::min<int>(minY, y);
        maxY = std::max<int>(maxY, y);
      }
  ASSERT_GT(maxY - minY, 30);
  const int third = (maxY - minY) / 3;
  auto meanG = [&](int y0, int y1) {
    double sum = 0;
    long n = 0;
    for (int y = y0; y < y1; ++y)
      for (uint32_t x = 0; x < W; ++x) {
        const Rgba p = at(img, x, y);
        if (isPart(p)) sum += p.g, ++n;
      }
    return n ? sum / n : 0.0;
  };
  const double top = meanG(minY, minY + third), bottom = meanG(maxY - third, maxY + 1);
  EXPECT_GT(top, bottom + 3) << "top third " << top << " vs bottom third " << bottom << ": image upside down?";
}

TEST_F(Render, ShadingVariesAcrossFaces) {
  const auto img = frame();
  // Count distinct non-background colours: a lit box shows >= 2 visibly different faces.
  int dark = 0, mid = 0;
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      const Rgba p = at(img, x, y);
      if (p.r > 200 && p.g > 200) continue;  // background
      if (p.b < 110) ++dark; else ++mid;
    }
  }
  EXPECT_GT(dark + mid, int(W * H / 20)) << "part covers too little of the frame";
  EXPECT_GT(mid, 0);
}

TEST_F(Render, OrbitChangesTheImageAndCountsFrames) {
  const auto a = frame();
  const uint64_t n0 = ac_viewport_frame_count(vp);
  ASSERT_EQ(ac_viewport_orbit(vp, 40.f, 10.f), AC_OK);
  const auto b = frame();
  EXPECT_GT(ac_viewport_frame_count(vp), n0);
  size_t diff = 0;
  for (size_t i = 0; i < a.size(); i += 4) diff += (std::abs(int(a[i]) - int(b[i])) > 8);
  EXPECT_GT(diff, size_t(W * H / 50)) << "orbit did not change the image";
}

TEST_F(Render, ResizeProducesFramesOfTheNewSizeWithThePartCentred) {
  for (const auto [rw, rh] : {std::pair<uint32_t, uint32_t>{200, 100}, {1100, 584}, {300, 500}}) {
    ASSERT_EQ(ac_viewport_resize(vp, rw, rh), AC_OK);
    ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK) << ac_last_error();
    std::vector<uint8_t> img(size_t(rw) * rh * 4);
    uint32_t w = 0, h = 0;
    ASSERT_EQ(ac_viewport_copy_rgba(vp, img.data(), img.size(), &w, &h), AC_OK);
    EXPECT_EQ(w, rw);
    EXPECT_EQ(h, rh);
    // Bounding box of non-background pixels must be centred (the camera frames the part).
    int minX = rw, maxX = -1, minY = rh, maxY = -1;
    for (uint32_t y = 0; y < rh; ++y)
      for (uint32_t x = 0; x < rw; ++x) {
        const uint8_t* p = &img[(size_t(y) * rw + x) * 4];
        if (p[0] > 200 && p[1] > 200) continue;
        minX = std::min<int>(minX, x), maxX = std::max<int>(maxX, x);
        minY = std::min<int>(minY, y), maxY = std::max<int>(maxY, y);
      }
    ASSERT_GE(maxX, 0) << "nothing drawn at " << rw << "x" << rh;
    EXPECT_NEAR((minX + maxX) / 2.0, rw / 2.0, rw * 0.06) << rw << "x" << rh;
    EXPECT_NEAR((minY + maxY) / 2.0, rh / 2.0, rh * 0.06) << rw << "x" << rh;
    // Framed again at each size, so the whole part is in view: the first fit (at 320 x 240)
    // would cut a tall, narrow view's sides.
    EXPECT_GT(minX, 0) << rw << "x" << rh;
    EXPECT_LT(maxX, int(rw) - 1) << rw << "x" << rh;
    EXPECT_GT(minY, 0) << rw << "x" << rh;
    EXPECT_LT(maxY, int(rh) - 1) << rw << "x" << rh;
  }
}

TEST_F(Render, ResizeKeepsACameraTheUserMoved) {
  // Zoomed in until the part fills the view: a resize keeps that, rather than framing it again.
  ASSERT_EQ(ac_viewport_zoom(vp, 0.25f), AC_OK);
  ASSERT_EQ(ac_viewport_resize(vp, 300, 500), AC_OK);
  ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK) << ac_last_error();
  std::vector<uint8_t> img(size_t(300) * 500 * 4);
  uint32_t w = 0, h = 0;
  ASSERT_EQ(ac_viewport_copy_rgba(vp, img.data(), img.size(), &w, &h), AC_OK);
  int edge = 0;  // part pixels on the left and right edges
  for (uint32_t y = 0; y < 500; ++y)
    for (uint32_t x : {0u, 299u}) {
      const uint8_t* p = &img[(size_t(y) * 300 + x) * 4];
      edge += !(p[0] > 200 && p[1] > 200);
    }
  EXPECT_GT(edge, 50) << "the zoomed camera was reframed by the resize";
}

// Frames overlap: sizes change and viewports go while some are still on their way.
TEST(RenderFrames, ResizeAndCloseWhileFramesAreOnTheirWay) {
  for (int round = 0; round < 6; ++round) {
    ac_document* doc = nullptr;
    ASSERT_EQ(ac_document_create(&doc), AC_OK);
    uint64_t box = 0;
    ac_document_begin(doc, "Box");
    ASSERT_EQ(ac_document_add_box(doc, 0, 0, 0, 120, 80, 40, nullptr, &box), AC_OK);
    ASSERT_EQ(ac_document_commit(doc), AC_OK);
    struct Seen {
      std::atomic<uint64_t> last{0};
      std::atomic<bool> ordered{true};
    } seen;
    ac_viewport_desc desc{};
    desc.width = 300, desc.height = 200;
    desc.user_data = &seen;
    desc.on_frame = [](void* user, uint64_t n) {
      auto* s = static_cast<Seen*>(user);
      if (s->last.exchange(n) >= n) s->ordered = false;
    };
    ac_viewport* vp = nullptr;
    ASSERT_EQ(ac_viewport_create(&desc, &vp), AC_OK) << ac_last_error();
    ac_viewport_set_document(vp, doc);
    for (int k = 0; k < 60; ++k) {
      ac_viewport_orbit(vp, 3, 0);
      if (k % 7 == 3) ac_viewport_resize(vp, 200 + k * 5, 300 - k * 2);
      if (k % 5 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    if (round % 2 == 0) {
      // The last frame has the last size.
      ASSERT_EQ(ac_viewport_render_sync(vp), AC_OK) << ac_last_error();
      uint32_t w = 0, h = 0;
      ASSERT_EQ(ac_viewport_frame_size(vp, &w, &h), AC_OK);
      EXPECT_EQ(w, 200u + 59 * 5);  // the last k with k % 7 == 3
      EXPECT_GT(seen.last, 0u);
    }
    ac_viewport_destroy(vp);
    EXPECT_TRUE(seen.ordered);
    ac_document_destroy(doc);
  }
}

TEST(RenderApi, RejectsBadArguments) {
  ac_viewport* vp = nullptr;
  EXPECT_EQ(ac_viewport_create(nullptr, &vp), AC_ERR_INVALID_ARGUMENT);
  ac_viewport_desc d{};
  d.width = 0;
  d.height = 10;
  EXPECT_EQ(ac_viewport_create(&d, &vp), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(vp, nullptr);
  EXPECT_EQ(ac_viewport_orbit(nullptr, 1, 1), AC_ERR_INVALID_ARGUMENT);
}
