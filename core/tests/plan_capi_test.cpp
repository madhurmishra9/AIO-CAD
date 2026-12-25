// SPDX-License-Identifier: GPL-3.0-or-later
// ac_plan_info: the room schedule and spaces through the C ABI.
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <string>

#include "aiocad_core.h"

namespace {

uint64_t make(ac_document* d, const char* type, const char* name = nullptr) {
  uint64_t id = 0;
  EXPECT_EQ(ac_document_create_entity(d, type, name, &id), AC_OK);
  return id;
}

nlohmann::json info(ac_document* d) {
  size_t len = 0;
  EXPECT_EQ(ac_plan_info(d, 0, nullptr, 0, &len), AC_OK);
  std::string s(len + 1, '\0');
  EXPECT_EQ(ac_plan_info(d, 0, s.data(), s.size(), &len), AC_OK);
  s.resize(len);
  return nlohmann::json::parse(s);
}

void wall(ac_document* d, double x0, double y0, double x1, double y1, double t) {
  const uint64_t w = make(d, "wall");
  EXPECT_EQ(ac_document_set_point(d, w, "start", x0, y0), AC_OK);
  EXPECT_EQ(ac_document_set_point(d, w, "end", x1, y1), AC_OK);
  EXPECT_EQ(ac_document_set_number(d, w, "thickness", t), AC_OK);
}

}  // namespace

TEST(PlanCApi, ThePlanGoesToRenderers) {
  ac_document* d = nullptr;
  ASSERT_EQ(ac_document_create(&d), AC_OK);
  ASSERT_EQ(ac_document_begin(d, "walls"), AC_OK);
  wall(d, 0, 0, 4000, 0, 200);
  wall(d, 4000, 0, 4000, 3000, 200);
  ASSERT_EQ(ac_document_commit(d), AC_OK);
  for (const char* format : {"gltf", "obj", "stl"}) {
    const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/plan." + (format == std::string("gltf") ? "glb" : format == std::string("obj") ? "zip" : "stl");
    const std::string options = std::string("{\"title\":\"My house\",\"format\":\"") + format + "\"}";
    ac_job* job = nullptr;
    ASSERT_EQ(ac_job_export_part(d, path.c_str(), options.c_str(), nullptr, nullptr, &job), AC_OK) << ac_last_error();
    ASSERT_EQ(ac_job_wait(job, 60000), AC_OK);
    // STL is for printing solids: there are none.
    int32_t status = 1;
    ASSERT_EQ(ac_job_status(job, &status), AC_OK);
    EXPECT_EQ(status, format == std::string("stl") ? AC_ERR_STATE : AC_OK) << format << ac_last_error();
    if (format != std::string("stl")) {
      char report[400];
      size_t n = 0;
      ASSERT_EQ(ac_job_report(job, report, sizeof report, &n), AC_OK);
      EXPECT_NE(std::string(report).find("\"triangles\":"), std::string::npos) << report;
    }
    ac_job_destroy(job);
  }
  ac_document_destroy(d);
}

TEST(PlanCApi, ScheduleAndSpaces) {
  ac_document* d = nullptr;
  ASSERT_EQ(ac_document_create(&d), AC_OK);
  EXPECT_EQ(info(d)["rows"].size(), 0u);
  ASSERT_EQ(ac_document_begin(d, "plan"), AC_OK);
  // A 4 m x 3 m box of 200 mm centre-line walls, split by a 100 mm wall at x = 2000.
  wall(d, 0, 0, 4000, 0, 200);
  wall(d, 4000, 0, 4000, 3000, 200);
  wall(d, 4000, 3000, 0, 3000, 200);
  wall(d, 0, 3000, 0, 0, 200);
  wall(d, 2000, 0, 2000, 3000, 100);
  const uint64_t room = make(d, "room", "Bedroom");
  ASSERT_EQ(ac_document_set_point(d, room, "label", 1000, 1500), AC_OK);
  const uint64_t stray = make(d, "room", "Garden");
  ASSERT_EQ(ac_document_set_point(d, stray, "label", 9000, 9000), AC_OK);

  EXPECT_EQ(info(d)["rows"].size(), 0u);  // the committed state only
  ASSERT_EQ(ac_document_commit(d), AC_OK);
  auto j = info(d);
  ASSERT_EQ(j["rows"].size(), 2u);
  EXPECT_EQ(j["rows"][0]["room"], room);
  EXPECT_EQ(j["rows"][0]["name"], "Bedroom");
  const double carpet = (2000 - 100 - 50) * (3000 - 200.0);
  EXPECT_NEAR(j["rows"][0]["carpet"].get<double>(), carpet, 1);
  EXPECT_NEAR(j["rows"][0]["perimeter"].get<double>(), 2 * (1850 + 2800.0), 0.01);
  EXPECT_EQ(j["rows"][1]["room"], 0);
  EXPECT_NEAR(j["floor_built_up"].get<double>(), 4200 * 3200.0, 1);
  EXPECT_NEAR(j["built_up"].get<double>(), 4200 * 3200.0, 1);  // the rooms' shares add up

  // The garden's label is outside every space.
  bool found = false;
  for (const auto& r : j["rooms"]) {
    if (r["id"] == stray) {
      found = true;
      EXPECT_EQ(r["space"], -1);
      EXPECT_FALSE(r["problem"].get<std::string>().empty());
    }
  }
  EXPECT_TRUE(found);
  ASSERT_GE(j["spaces"].size(), 2u);
  EXPECT_TRUE(j["spaces"][0]["enclosed"].get<bool>());
  EXPECT_EQ(j["spaces"][0]["room"], room);
  EXPECT_EQ(j["spaces"][0]["ring"].size(), 8u);  // a rectangle, x and y per corner

  ac_document_destroy(d);
  size_t len = 0;
  EXPECT_EQ(ac_plan_info(nullptr, 0, nullptr, 0, &len), AC_ERR_INVALID_ARGUMENT);
}
