// SPDX-License-Identifier: GPL-3.0-or-later
// Making sheets through the C ABI (ADR-022): the usual views, title blocks, projections, sections.
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <functional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "aiocad_core.h"

using nlohmann::json;

namespace {

struct Doc {
  ac_document* d = nullptr;
  Doc() { EXPECT_EQ(ac_document_create(&d), AC_OK); }
  ~Doc() { ac_document_destroy(d); }
  json text(const std::function<int32_t(char*, size_t, size_t*)>& f) const {
    size_t len = 0;
    EXPECT_EQ(f(nullptr, 0, &len), AC_OK) << ac_last_error();
    std::string s(len + 1, '\0');
    EXPECT_EQ(f(s.data(), s.size(), &len), AC_OK);
    s.resize(len);
    return json::parse(s);
  }
  json info() const {
    return text([&](char* b, size_t c, size_t* n) { return ac_sheet_info(d, b, c, n); });
  }
  json fields(uint64_t insert) const {
    return text([&](char* b, size_t c, size_t* n) { return ac_sheet_fields(d, insert, b, c, n); });
  }
  uint64_t box(double w, double l, double h) {
    uint64_t body = 0;
    EXPECT_EQ(ac_document_add_box(d, 0, 0, 0, w, l, h, nullptr, &body), AC_OK) << ac_last_error();
    EXPECT_EQ(ac_part_wait_idle(d, 20000), AC_OK);
    return body;
  }
  // Round holes (x, y, radius) through `depth` from below.
  void drill(uint64_t body, const std::vector<std::array<double, 3>>& holes, double depth) {
    edit([&] {
      uint64_t sketch = 0, cut = 0;
      ASSERT_EQ(ac_document_create_entity(d, "sketch", nullptr, &sketch), AC_OK);
      for (const auto& [x, y, r] : holes) {
        uint64_t c = 0;
        ASSERT_EQ(ac_document_create_entity(d, "circle", nullptr, &c), AC_OK);
        ASSERT_EQ(ac_document_set_ref(d, c, "owner", sketch), AC_OK);
        ASSERT_EQ(ac_document_set_point(d, c, "centre", x, y), AC_OK);
        ASSERT_EQ(ac_document_set_number(d, c, "radius", r), AC_OK);
      }
      ASSERT_EQ(ac_document_create_entity(d, "extrude", nullptr, &cut), AC_OK);
      ASSERT_EQ(ac_document_set_ref(d, cut, "sketch", sketch), AC_OK);
      ASSERT_EQ(ac_document_set_ref(d, cut, "body", body), AC_OK);
      ASSERT_EQ(ac_document_set_string(d, cut, "result", "cut"), AC_OK);
      ASSERT_EQ(ac_document_set_number(d, cut, "length", depth), AC_OK);
    });
  }
  // Runs an export job; its report.
  json exported(const std::function<int32_t(ac_job**)>& start) const {
    ac_job* job = nullptr;
    EXPECT_EQ(start(&job), AC_OK) << ac_last_error();
    if (!job) return {};
    EXPECT_EQ(ac_job_wait(job, 60000), AC_OK);
    int32_t status = -1;
    EXPECT_EQ(ac_job_status(job, &status), AC_OK);
    EXPECT_EQ(status, AC_OK);
    const json report = text([&](char* b, size_t c, size_t* n) { return ac_job_report(job, b, c, n); });
    ac_job_destroy(job);
    return report;
  }
  uint64_t sheet(const json& options) {
    uint64_t id = 0;
    EXPECT_EQ(ac_sheet_add(d, options.dump().c_str(), &id), AC_OK) << ac_last_error();
    return id;
  }
  std::vector<uint64_t> list(const char* type) const {
    size_t n = 0;
    EXPECT_EQ(ac_document_list(d, type, nullptr, 0, &n), AC_OK);
    std::vector<uint64_t> ids(n);
    EXPECT_EQ(ac_document_list(d, type, ids.data(), n, &n), AC_OK);
    return ids;
  }
  void edit(const std::function<void()>& f) {
    ASSERT_EQ(ac_document_begin(d, "edit"), AC_OK);
    f();
    ASSERT_EQ(ac_document_commit(d), AC_OK) << ac_last_error();
  }
  double number(uint64_t id, const char* prop) const {
    double v = NAN;
    EXPECT_EQ(ac_document_get_number(d, id, prop, &v), AC_OK) << ac_last_error();
    return v;
  }
  std::pair<double, double> point(uint64_t id, const char* prop) const {
    double x = NAN, y = NAN;
    EXPECT_EQ(ac_document_get_point(d, id, prop, &x, &y), AC_OK) << ac_last_error();
    return {x, y};
  }
};

}  // namespace

// The largest standard scale at which three views and the title block fit, whatever the paper.
TEST(SheetCApi, UsualViewsFit) {
  for (const char* projection : {"first", "third"}) {
    for (const auto& [paper, across] : std::vector<std::pair<std::string, bool>>{{"A4", false}, {"A4", true}, {"A3", true}, {"A0", true}, {"Letter", true}}) {
      Doc t;
      t.box(120, 80, 40);
      const uint64_t s = t.sheet({{"paper", paper}, {"landscape", across}, {"projection", projection}, {"content", "part"},
                                  {"title", paper == "A4" && !across ? "iso-small" : "iso-large"}});
      const json info = t.info()["sheets"][0];
      EXPECT_EQ(info["id"], s);
      EXPECT_NE(info["title"], 0);
      const auto views = t.list("view");
      ASSERT_GE(views.size(), 3u) << paper;
      const double scale = t.number(views[0], "scale");
      const double sizes[][2] = {{120, 40}, {80, 40}, {120, 80}};
      std::vector<std::array<double, 4>> boxes;
      for (int k = 0; k < 3; ++k) {
        EXPECT_EQ(t.number(views[size_t(k)], "scale"), scale);
        const auto [x, y] = t.point(views[size_t(k)], "position");
        const double w = sizes[k][0] / scale / 2, h = sizes[k][1] / scale / 2;
        boxes.push_back({x - w, y - h, x + w, y + h});
        EXPECT_GT(boxes.back()[0], info["frame"][0].get<double>()) << paper << k;
        EXPECT_GT(boxes.back()[1], info["frame"][1].get<double>()) << paper << k;
        EXPECT_LT(boxes.back()[2], info["frame"][2].get<double>()) << paper << k;
        EXPECT_LT(boxes.back()[3], info["frame"][3].get<double>()) << paper << k;
      }
      EXPECT_NEAR(boxes[0][1], boxes[1][1], 1e-9);  // front and side in line
      EXPECT_NEAR(boxes[0][0], boxes[2][0], 1e-9);  // front and top
      EXPECT_LT(boxes[0][2], boxes[1][0]);
      EXPECT_EQ(boxes[2][3] < boxes[0][1], std::string(projection) == "first");
    }
  }
}

TEST(SheetCApi, KnownScales) {
  Doc t;
  t.box(120, 80, 40);
  // A3: 200 x 120 in two columns and rows go on 390 x 277 at 1:1.
  t.sheet({{"content", "part"}});
  EXPECT_EQ(t.number(t.list("view")[0], "scale"), 1);
  t.sheet({{"paper", "A4"}});
  EXPECT_EQ(t.info()["sheets"][0]["name"], "Sheet 1");
  EXPECT_EQ(t.info()["sheets"][1]["name"], "Sheet 2");
  Doc little;
  little.box(12, 8, 4);
  little.sheet({{"content", "part"}});
  EXPECT_EQ(little.number(little.list("view")[0], "scale"), 0.1);
  Doc large;
  large.box(1200, 800, 400);
  large.sheet({{"content", "part"}, {"scale", 50}});
  EXPECT_EQ(large.number(large.list("view")[0], "scale"), 50);
}

TEST(SheetCApi, TitleBlocks) {
  Doc t;
  uint64_t s = t.sheet({{"name", "Lid"}});
  for (const json all = t.info(); const auto& name : all["title_blocks"]) {
    ASSERT_EQ(ac_sheet_set_title_block(t.d, s, name.get<std::string>().c_str()), AC_OK) << ac_last_error();
    const uint64_t title = t.info()["sheets"][0]["title"];
    const json fields = t.fields(title);
    EXPECT_GE(fields.size(), 7u);
    EXPECT_EQ(t.list("insert").size(), 1u);
    if (name == "iso-large") {
      EXPECT_EQ(fields[1]["text"], "{sheet}");
      t.edit([&] { ASSERT_EQ(ac_document_set_strings(t.d, title, "fields", R"(["NUMBER", "A-100", "REVISION", "2"])"), AC_OK) << ac_last_error(); });
    }
  }
  // What was filled in is still there.
  const json fields = t.fields(t.info()["sheets"][0]["title"]);
  bool found = false;
  for (const auto& f : fields) found = found || (f["tag"] == "NUMBER" && f["text"] == "A-100");
  EXPECT_TRUE(found);
  // On other paper it stays in the corner.
  ASSERT_EQ(ac_sheet_set_paper(t.d, s, "A1", 0), AC_OK) << ac_last_error();
  EXPECT_NE(t.info()["sheets"][0]["title"], 0);
  EXPECT_EQ(t.info()["sheets"][0]["width"], 594);
  // One of one's own, and none.
  uint64_t block = 0;
  t.edit([&] { ASSERT_EQ(ac_document_create_entity(t.d, "block", "Mine", &block), AC_OK); });
  ASSERT_EQ(ac_sheet_set_title_block(t.d, s, ("#" + std::to_string(block)).c_str()), AC_OK) << ac_last_error();
  EXPECT_NE(t.info()["sheets"][0]["title"], 0);
  ASSERT_EQ(ac_sheet_set_title_block(t.d, s, ""), AC_OK);
  EXPECT_EQ(t.info()["sheets"][0]["title"], 0);
  EXPECT_EQ(ac_sheet_set_title_block(t.d, s, "fancy"), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_sheet_set_title_block(t.d, s, "#99999"), AC_ERR_NOT_FOUND);
}

TEST(SheetCApi, ProjectAndCut) {
  Doc t;
  t.box(120, 80, 40);
  const uint64_t s = t.sheet({{"paper", "A2"}});
  uint64_t front = 0, v = 0;
  ASSERT_EQ(ac_sheet_add_view(t.d, s, 0, "front", 200, 200, 2, &front), AC_OK) << ac_last_error();
  // Beside it: in line, whatever the height it was put at. First angle: from the left.
  ASSERT_EQ(ac_sheet_project_view(t.d, front, 300, 220, &v), AC_OK) << ac_last_error();
  EXPECT_NEAR(t.point(v, "position").second, 200, 1e-9);
  EXPECT_NEAR(t.point(v, "position").first, 300, 1e-9);
  EXPECT_EQ(t.number(v, "scale"), 2);
  double area[4];
  ASSERT_EQ(ac_sheet_view_area(t.d, v, area), AC_OK);
  EXPECT_NEAR(area[2] - area[0], 40, 1e-4);
  EXPECT_NEAR(area[3] - area[1], 20, 1e-4);
  t.edit([&] { ASSERT_EQ(ac_document_set_number(t.d, front, "scale", 1), AC_OK); });
  EXPECT_EQ(t.number(v, "scale"), 1);
  // An upright cut through its middle, put on the right: it looks to the right.
  const auto axes = [&](uint64_t view) {
    double a[6];
    size_t n = 0;
    EXPECT_EQ(ac_document_get_numbers(t.d, view, "axes", a, 6, &n), AC_OK);
    return std::vector<double>(a, a + 6);
  };
  for (const auto& [x, right] : {std::pair{320.0, true}, std::pair{80.0, false}}) {
    ASSERT_EQ(ac_sheet_section_view(t.d, front, 200, 250, 200, 150, x, 300, &v), AC_OK) << ac_last_error();
    EXPECT_NEAR(t.point(v, "position").second, 200, 1e-9);
    // Looking along +x, y points to the left.
    EXPECT_NEAR(axes(v)[1], right ? -1 : 1, 1e-9);
    EXPECT_NEAR(t.number(v, "cut_at"), right ? -60 : 60, 1e-9);
  }
  // The second one has the next letter.
  char letter[8];
  size_t n = 0;
  ASSERT_EQ(ac_document_get_string(t.d, v, "letter", letter, sizeof letter, &n), AC_OK);
  EXPECT_STREQ(letter, "B");
  EXPECT_EQ(ac_sheet_section_view(t.d, front, 200, 250, 200, 250, 300, 300, &v), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_sheet_project_view(t.d, s, 0, 0, &v), AC_ERR_NOT_FOUND);
  EXPECT_EQ(ac_sheet_add_view(t.d, s, 0, "sideways", 0, 0, 0, &v), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_sheet_add_view(t.d, s, 0, "front", NAN, 0, 0, &v), AC_ERR_INVALID_ARGUMENT);
}

// Two of a box in an assembly, one standing on the other: dragged, on a sheet and exported.
TEST(SheetCApi, AnAssembly) {
  Doc t;
  const uint64_t body = t.box(120, 80, 40);
  uint64_t all = 0, a = 0, b = 0;
  const auto put = [&](uint64_t* out, double x, double z) {
    ASSERT_EQ(ac_document_create_entity(t.d, "instance", nullptr, out), AC_OK);
    ASSERT_EQ(ac_document_set_ref(t.d, *out, "owner", all), AC_OK);
    ASSERT_EQ(ac_document_set_ref(t.d, *out, "body", body), AC_OK);
    const double place[7] = {x, 0, z, 0, 0, 0, 1};
    ASSERT_EQ(ac_document_set_numbers(t.d, *out, "place", place, 7), AC_OK) << ac_last_error();
  };
  t.edit([&] {
    ASSERT_EQ(ac_document_create_entity(t.d, "assembly", "Tower", &all), AC_OK);
    put(&a, 0, 0), put(&b, 10, 90);
    ASSERT_EQ(ac_document_set_bool(t.d, a, "fixed", 1), AC_OK);
  });
  const auto state = [&] {
    EXPECT_EQ(ac_part_wait_idle(t.d, 20000), AC_OK);
    return t.text([&](char* x, size_t c, size_t* n) { return ac_part_state(t.d, x, c, n); })["assemblies"][0];
  };
  EXPECT_EQ(state()["parts"][0]["freedom"], 0);
  EXPECT_EQ(state()["parts"][1]["freedom"], 6);
  // Dragged, let go of without a label, and again with one.
  const double from[3] = {10, 0, 90}, to[3] = {0, 0, 40};
  int32_t moved = -1;
  const uint64_t revision = ac_document_revision(t.d);
  ASSERT_EQ(ac_part_drag(t.d, b, from, to), AC_OK);
  EXPECT_NEAR(state()["parts"][1]["place"][2], 40, 1e-9);
  ASSERT_EQ(ac_part_drop(t.d, nullptr, &moved), AC_OK);
  EXPECT_EQ(moved, 0);
  EXPECT_NEAR(state()["parts"][1]["place"][2], 90, 1e-9);
  EXPECT_EQ(ac_document_revision(t.d), revision);
  ASSERT_EQ(ac_part_drag(t.d, b, from, to), AC_OK);
  ASSERT_EQ(ac_part_drop(t.d, "Move part", &moved), AC_OK) << ac_last_error();
  EXPECT_EQ(moved, 1);
  double place[7];
  size_t n = 0;
  ASSERT_EQ(ac_document_get_numbers(t.d, b, "place", place, 7, &n), AC_OK);
  EXPECT_NEAR(place[2], 40, 1e-9);
  state();

  // The usual views, 80 high; one beside it and a section show the same.
  const uint64_t s = t.sheet({{"paper", "A2"}, {"content", "part"}, {"assembly", all}});
  uint64_t v = 0, w = 0;
  ASSERT_EQ(ac_sheet_add_view(t.d, s, all, "front", 200, 200, 1, &v), AC_OK) << ac_last_error();
  double area[4];
  ASSERT_EQ(ac_sheet_view_area(t.d, v, area), AC_OK);
  EXPECT_NEAR(area[3] - area[1], 80, 1e-4);
  EXPECT_NEAR(area[2] - area[0], 120, 1e-4);
  ASSERT_EQ(ac_sheet_section_view(t.d, v, 200, 260, 200, 140, 400, 200, &w), AC_OK) << ac_last_error();
  char kind[16];
  ASSERT_EQ(ac_document_get_string(t.d, w, "kind", kind, sizeof kind, &n), AC_OK);
  EXPECT_STREQ(kind, "assembly");
  size_t count = 0;
  ASSERT_EQ(ac_sheet_auto_dimensions(t.d, v, &count), AC_OK) << ac_last_error();
  EXPECT_GE(count, 2u);
  EXPECT_EQ(ac_sheet_add_view(t.d, s, body, "front", 200, 200, 1, &v), AC_ERR_STATE);

  // As STL: 24 triangles; as DXF, with the section's hatches.
  const std::string stl = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/assembly.stl", dxf = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/assembly.dxf";
  const std::string options = json{{"format", "stl"}, {"assembly", all}}.dump();
  EXPECT_EQ(t.exported([&](ac_job** j) { return ac_job_export_part(t.d, stl.c_str(), options.c_str(), nullptr, nullptr, j); })["triangles"], 24);
  t.exported([&](ac_job** j) { return ac_job_export_dxf(t.d, dxf.c_str(), "AC1027", "Tower", 0, nullptr, nullptr, j); });
}

TEST(SheetCApi, OfADrawing) {
  Doc t;
  uint64_t line = 0;
  t.edit([&] {
    ASSERT_EQ(ac_document_create_entity(t.d, "line", nullptr, &line), AC_OK);
    ASSERT_EQ(ac_document_set_point(t.d, line, "end", 12000, 9000), AC_OK);
  });
  t.sheet({{"content", "model"}});
  const uint64_t v = t.list("view").at(0);
  EXPECT_EQ(t.number(v, "scale"), 50);  // 240 x 180 on 380 x 226
  EXPECT_NEAR(t.number(v, "width"), 250, 1e-6);
  EXPECT_NEAR(t.point(v, "target").first, 6000, 1e-6);
  // One more, of all of it and of a part.
  const uint64_t s = t.info()["sheets"][0]["id"];
  uint64_t all = 0, part = 0;
  double area[4];
  ASSERT_EQ(ac_sheet_add_drawing_view(t.d, s, 0, 0, 0, 0, 100, 100, 0, 0, &all), AC_OK) << ac_last_error();
  EXPECT_EQ(t.number(all, "scale"), 100);  // 120 x 90 on half of 390 x 277
  ASSERT_EQ(ac_sheet_view_area(t.d, all, area), AC_OK);
  EXPECT_NEAR(area[0], 100 - 62, 1e-6);
  EXPECT_NEAR(area[3], 100 + 47, 1e-6);
  ASSERT_EQ(ac_sheet_add_drawing_view(t.d, s, 0, 0, 5000, 4000, 100, 100, 100, 0, &part), AC_OK) << ac_last_error();
  EXPECT_EQ(t.number(part, "width"), 50);
  Doc empty;
  const uint64_t e = empty.sheet({{"content", "model"}});  // nothing to show: just the sheet
  EXPECT_TRUE(empty.list("view").empty());
  EXPECT_EQ(ac_sheet_add_drawing_view(empty.d, e, 0, 0, 0, 0, 100, 100, 0, 0, &all), AC_ERR_INVALID_ARGUMENT);
}

TEST(SheetCApi, CopyAndOrder) {
  Doc t;
  t.box(120, 80, 40);
  const uint64_t a = t.sheet({{"name", "One"}, {"content", "part"}}), b = t.sheet({{"name", "Two"}});
  uint64_t copy = 0;
  ASSERT_EQ(ac_sheet_copy(t.d, a, &copy), AC_OK) << ac_last_error();
  const auto order = [&] {
    std::vector<uint64_t> ids;
    for (const json all = t.info(); const auto& s : all["sheets"]) ids.push_back(s["id"]);
    return ids;
  };
  EXPECT_EQ(order(), (std::vector<uint64_t>{a, copy, b}));
  EXPECT_EQ(t.list("view").size(), 8u);
  // The copies' views follow the copies.
  const auto views = t.list("view");
  uint64_t parent = 0;
  ASSERT_EQ(ac_document_get_ref(t.d, views[5], "parent", &parent), AC_OK);
  EXPECT_EQ(parent, views[4]);
  ASSERT_EQ(ac_sheet_move(t.d, b, a), AC_OK);
  EXPECT_EQ(order(), (std::vector<uint64_t>{b, a, copy}));
  ASSERT_EQ(ac_sheet_move(t.d, b, 0), AC_OK);
  EXPECT_EQ(order(), (std::vector<uint64_t>{a, copy, b}));
  // One undo each.
  for (int k = 0; k < 3; ++k) ASSERT_EQ(ac_document_undo(t.d), AC_OK);
  EXPECT_EQ(order(), (std::vector<uint64_t>{a, b}));
}

TEST(SheetCApi, AutomaticDimensions) {
  Doc t;
  t.box(120, 80, 40);
  uint64_t body = t.list("body").at(0);
  t.drill(body, {{20, 20, 5}, {100, 20, 5}, {60, 40, 15}}, 40);
  t.sheet({{"content", "part"}});
  const auto views = t.list("view");  // front, side, top, iso
  size_t n = 0;
  ASSERT_EQ(ac_sheet_auto_dimensions(t.d, views[2], &n), AC_OK) << ac_last_error();
  const auto said = [&](uint64_t view) {
    std::multiset<std::string> out;
    for (uint64_t id : t.list("dimension")) {
      uint64_t on = 0;
      EXPECT_EQ(ac_document_get_ref(t.d, id, "view", &on), AC_OK);
      if (on != view) continue;
      char buf[64];
      size_t len = 0;
      EXPECT_EQ(ac_dimension_text(t.d, id, buf, sizeof buf, &len, nullptr), AC_OK);
      out.insert(buf);
    }
    return out;
  };
  // Across: 20, 60, 100 and all of it; up: 20, 40, all; two sizes of holes, and three marks.
  EXPECT_EQ(said(views[2]), (std::multiset<std::string>{"20", "60", "100", "120", "20", "40", "80", "2× Ø10", "Ø30"}));
  EXPECT_EQ(t.list("centre_mark").size(), 3u);
  EXPECT_EQ(n, 12u);
  // Again: nothing more. One undo takes it all away.
  ASSERT_EQ(ac_sheet_auto_dimensions(t.d, views[2], &n), AC_OK);
  EXPECT_EQ(n, 0u);
  ASSERT_EQ(ac_sheet_auto_dimensions(t.d, views[0], &n), AC_OK);
  EXPECT_EQ(said(views[0]), (std::multiset<std::string>{"120", "40"}));
  EXPECT_EQ(ac_sheet_auto_dimensions(t.d, views[3], &n), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_sheet_auto_dimensions(t.d, body, &n), AC_ERR_NOT_FOUND);
  ASSERT_EQ(ac_document_undo(t.d), AC_OK);
  ASSERT_EQ(ac_document_undo(t.d), AC_OK);
  EXPECT_EQ(t.list("dimension").size(), 2u);  // the box's own
}

// A sheet of a real part as a DXF layout and as a PDF page. CI reads both with other programs.
TEST(SheetCApi, ExportsDxfAndPdf) {
  Doc t;
  const uint64_t body = t.box(120, 80, 40);
  t.drill(body, {{20, 20, 5}, {100, 20, 5}, {60, 40, 15}}, 40);
  t.sheet({{"content", "part"}, {"title", "iso-large"}, {"paper", "A3"}});
  const auto views = t.list("view");
  size_t n = 0;
  ASSERT_EQ(ac_sheet_auto_dimensions(t.d, views[2], &n), AC_OK) << ac_last_error();
  const std::string out = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/part_sheet";
  const json dxf = t.exported([&](ac_job** job) {
    return ac_job_export_dxf(t.d, (out + ".dxf").c_str(), nullptr, "Bracket", 0, nullptr, nullptr, job);
  });
  EXPECT_TRUE(dxf["left_out"].empty()) << dxf;
  EXPECT_NE(dxf["notes"].dump().find("1 sheet was written as a layout"), std::string::npos) << dxf;
  EXPECT_EQ(dxf["notes"].size(), 1u) << dxf;  // nothing of the sketches' constraints
  // 12 lines a view at least, nine dimensions, the circles, the title block.
  EXPECT_GT(dxf["converted"].get<int>(), 60);
  const json pdf = t.exported([&](ac_job** job) {
    return ac_job_export_sheets_pdf(t.d, (out + ".pdf").c_str(), R"({"title":"Bracket"})", nullptr, nullptr, job);
  });
  EXPECT_EQ(pdf["pages"].size(), 1u) << pdf;
}
