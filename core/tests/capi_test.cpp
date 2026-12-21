#include <gtest/gtest.h>

#include <string>

#include "omnicad_core.h"

TEST(CApi, Versions) {
  EXPECT_STREQ(oc_version(), "0.0.1");
  EXPECT_EQ(std::string(oc_occt_version()).rfind("7.9", 0), 0u) << oc_occt_version();
  EXPECT_NE(std::string(oc_renderer_version()), "");
}

TEST(CApi, BoxVolume) {
  double v = 0;
  ASSERT_EQ(oc_box_volume(10, 20, 30, &v), OC_OK);
  EXPECT_NEAR(v, 6000.0, 1e-9);
}

TEST(CApi, ErrorsAreReportedNotThrown) {
  double v = 0;
  EXPECT_EQ(oc_box_volume(-1, 20, 30, &v), OC_ERR_INVALID_ARGUMENT);
  EXPECT_NE(std::string(oc_last_error()).find("positive"), std::string::npos) << oc_last_error();
  EXPECT_EQ(oc_box_volume(1, 1, 1, nullptr), OC_ERR_INVALID_ARGUMENT);
}

TEST(CApi, MeshStats) {
  int32_t tris = 0, segs = 0;
  ASSERT_EQ(oc_box_mesh_stats(40, 30, 20, &tris, &segs), OC_OK);
  EXPECT_EQ(tris, 12);
  EXPECT_EQ(segs, 12);
}
