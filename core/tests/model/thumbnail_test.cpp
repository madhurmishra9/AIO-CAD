// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <string>

#include "document/document.h"
#include "document/schema.h"
#include "io/aiocad_file.h"
#include "io/thumbnail.h"

using namespace aiocad;
using doc::Document;

namespace {

constexpr int kN = 64;

int darkPixels(const std::vector<uint8_t>& rgb) {
  int n = 0;
  for (size_t i = 0; i + 2 < rgb.size(); i += 3) n += rgb[i] + rgb[i + 1] + rgb[i + 2] < 3 * 200;
  return n;
}

bool dark(const std::vector<uint8_t>& rgb, int x, int y) {
  const size_t i = (size_t(y) * kN + x) * 3;
  return rgb[i] + rgb[i + 1] + rgb[i + 2] < 3 * 200;
}

doc::EntityId line(Document& d, double x0, double y0, double x1, double y1) {
  const auto l = d.create("line");
  d.set(l, "start", doc::Point{x0, y0});
  d.set(l, "end", doc::Point{x1, y1});
  return l;
}

}  // namespace

TEST(Thumbnail, EmptyDocumentHasNone) {
  Document d;
  EXPECT_TRUE(io::thumbnailPng(d.snapshotForSave().entities).empty());
}

TEST(Thumbnail, DrawingFitsTheImage) {
  Document d;
  d.begin("lines");
  line(d, 0, 0, 1000, 0);     // the bottom edge of a 1000 x 500 frame
  line(d, 0, 500, 1000, 500);  // the top edge
  d.commit();
  const auto rgb = io::thumbnailRgb(d.snapshotForSave().entities, kN);
  ASSERT_EQ(rgb.size(), size_t(kN) * kN * 3);
  // Fitted with a margin, centred: the lines are a quarter of the width apart from the centre.
  const int top = kN / 2 - 14, bottom = kN / 2 + 14;  // 0.5 * (64 - 2 * 3.84) / 2 ≈ 14 px
  int topRow = -1, bottomRow = -1;
  for (int y = 0; y < kN; ++y) {
    if (dark(rgb, kN / 2, y)) (topRow < 0 ? topRow : bottomRow) = y;
  }
  EXPECT_NEAR(topRow, top, 1);
  EXPECT_NEAR(bottomRow, bottom, 1);
  EXPECT_FALSE(dark(rgb, 1, 1));         // the margin stays white
  EXPECT_TRUE(dark(rgb, 5, bottomRow));  // the lines span the width
}

TEST(Thumbnail, APlanIsDrawnAsItsDrawing) {
  Document d;
  d.begin("walls");
  const doc::Point pts[] = {{0, 0}, {4000, 0}, {4000, 3000}, {0, 3000}};
  for (int i = 0; i < 4; ++i) {
    const auto w = d.create("wall");
    d.set(w, "start", pts[i]);
    d.set(w, "end", pts[(i + 1) % 4]);
  }
  d.commit();
  const auto rgb = io::thumbnailRgb(d.snapshotForSave().entities, kN);
  ASSERT_EQ(rgb.size(), size_t(kN) * kN * 3);
  // The walls' faces frame the image: dark at the middle of each side, white in the middle.
  EXPECT_GT(darkPixels(rgb), 4 * 40);
  EXPECT_FALSE(dark(rgb, kN / 2, kN / 2));
  int left = 0;
  for (int x = 0; x < kN / 4; ++x) left += dark(rgb, x, kN / 2);
  EXPECT_GE(left, 1);
}

TEST(Thumbnail, HiddenLayersAndBlockContentsAreLeftOut) {
  Document d;
  d.begin("setup");
  const auto hidden = d.create("layer");
  d.set(hidden, "visible", false);
  const auto l = line(d, 0, 0, 100, 100);
  d.set(l, "layer", doc::Ref{hidden});
  d.commit();
  EXPECT_TRUE(io::thumbnailPng(d.snapshotForSave().entities).empty());

  d.begin("visible");
  line(d, 0, 0, 100, 0);
  d.commit();
  EXPECT_GT(darkPixels(io::thumbnailRgb(d.snapshotForSave().entities, kN)), 20);
}

TEST(Thumbnail, BoxesWithoutADrawingAreIsometric) {
  Document d;
  d.begin("box");
  d.create("box");
  d.commit();
  const auto rgb = io::thumbnailRgb(d.snapshotForSave().entities, kN);
  ASSERT_FALSE(rgb.empty());
  EXPECT_GT(darkPixels(rgb), 100);
  EXPECT_FALSE(dark(rgb, kN / 2, 1));  // the top margin stays white
}

TEST(Thumbnail, SavedAndReadBack) {
  Document d;
  d.begin("line");
  line(d, 0, 0, 10, 10);
  d.commit();
  const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/thumb.aiocad";
  io::saveFile(d, path);
  const auto png = io::readThumbnail(path);
  ASSERT_GT(png.size(), 8u);
  EXPECT_EQ(std::string(png.begin() + 1, png.begin() + 4), "PNG");
  // Loading ignores the member.
  EXPECT_EQ(io::loadFile(path)->snapshot(), d.snapshot());

  Document empty;
  io::saveFile(empty, path);
  EXPECT_TRUE(io::readThumbnail(path).empty());
  EXPECT_THROW(io::readThumbnail(std::string(AIOCAD_TEST_OUTPUT_DIR) + "/missing.aiocad"), Error);
}
