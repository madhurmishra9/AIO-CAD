// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <string>

#include "aiocad_core.h"

TEST(CApi, Versions) {
  EXPECT_STREQ(ac_version(), "1.1.0");
  EXPECT_EQ(std::string(ac_occt_version()).rfind("7.9", 0), 0u) << ac_occt_version();
  EXPECT_NE(std::string(ac_renderer_version()), "");
}

TEST(CApi, BoxVolume) {
  double v = 0;
  ASSERT_EQ(ac_box_volume(10, 20, 30, &v), AC_OK);
  EXPECT_NEAR(v, 6000.0, 1e-9);
}

TEST(CApi, ErrorsAreReportedNotThrown) {
  double v = 0;
  EXPECT_EQ(ac_box_volume(-1, 20, 30, &v), AC_ERR_INVALID_ARGUMENT);
  EXPECT_NE(std::string(ac_last_error()).find("positive"), std::string::npos) << ac_last_error();
  EXPECT_EQ(ac_box_volume(1, 1, 1, nullptr), AC_ERR_INVALID_ARGUMENT);
}

TEST(CApi, MeshStats) {
  int32_t tris = 0, segs = 0;
  ASSERT_EQ(ac_box_mesh_stats(40, 30, 20, &tris, &segs), AC_OK);
  EXPECT_EQ(tris, 12);
  EXPECT_EQ(segs, 12);
}
