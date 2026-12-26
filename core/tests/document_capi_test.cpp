// SPDX-License-Identifier: GPL-3.0-or-later
// The document through the C ABI, as the Dart bindings use it.
#include <filesystem>
#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <vector>

#include "aiocad_core.h"

namespace {

struct Doc {
  ac_document* d = nullptr;
  Doc() { EXPECT_EQ(ac_document_create(&d), AC_OK); }
  ~Doc() { ac_document_destroy(d); }
};

std::string name(ac_document* d, uint64_t id) {
  size_t len = 0;
  EXPECT_EQ(ac_document_entity_name(d, id, nullptr, 0, &len), AC_OK);
  std::string s(len + 1, '\0');
  EXPECT_EQ(ac_document_entity_name(d, id, s.data(), s.size(), &len), AC_OK);
  s.resize(len);
  return s;
}

}  // namespace

TEST(DocumentCApi, EditUndoRedo) {
  Doc doc;
  ASSERT_EQ(ac_document_begin(doc.d, "Add box"), AC_OK);
  uint64_t id = 0;
  ASSERT_EQ(ac_document_create_entity(doc.d, "column", nullptr, &id), AC_OK);
  EXPECT_EQ(ac_document_set_number(doc.d, id, "width", 55.5), AC_OK);
  double w = 0;
  EXPECT_EQ(ac_document_get_number(doc.d, id, "width", &w), AC_OK);  // pending view
  EXPECT_DOUBLE_EQ(w, 55.5);
  ASSERT_EQ(ac_document_commit(doc.d), AC_OK);
  EXPECT_EQ(ac_document_revision(doc.d), 1u);
  EXPECT_EQ(ac_document_is_dirty(doc.d), 1);

  uint64_t layer = 0;
  EXPECT_EQ(ac_document_get_ref(doc.d, id, "layer", &layer), AC_OK);
  EXPECT_EQ(layer, AC_ENTITY_DEFAULT_LAYER);
  int32_t kind = -1;
  EXPECT_EQ(ac_document_get_kind(doc.d, id, "colour", &kind), AC_OK);
  EXPECT_EQ(kind, AC_VALUE_COLOUR);

  EXPECT_EQ(ac_document_can_undo(doc.d), 1);
  EXPECT_EQ(ac_document_undo(doc.d), AC_OK);
  EXPECT_EQ(ac_document_exists(doc.d, id), 0);
  EXPECT_EQ(ac_document_redo(doc.d), AC_OK);
  EXPECT_EQ(ac_document_exists(doc.d, id), 1);
  EXPECT_EQ(ac_document_redo(doc.d), AC_ERR_STATE);
}

TEST(DocumentCApi, ErrorsAndStrings) {
  Doc doc;
  EXPECT_EQ(ac_document_set_bool(doc.d, AC_ENTITY_DEFAULT_LAYER, "visible", 0), AC_ERR_STATE);
  EXPECT_NE(std::string(ac_last_error()).find("transaction"), std::string::npos);
  ASSERT_EQ(ac_document_begin(doc.d, "bad"), AC_OK);
  uint64_t id = 0;
  EXPECT_EQ(ac_document_create_entity(doc.d, "teapot", nullptr, &id), AC_ERR_INVALID_ARGUMENT);
  ASSERT_EQ(ac_document_create_entity(doc.d, "column", "A very long name", &id), AC_OK);
  EXPECT_EQ(ac_document_set_string(doc.d, id, "width", "wide"), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_document_set_number(doc.d, id, "no_such", 1), AC_ERR_NOT_FOUND);
  EXPECT_EQ(ac_document_set_number(doc.d, id, "height", -3), AC_OK);
  EXPECT_EQ(ac_document_commit(doc.d), AC_ERR_INVALID_ARGUMENT);
  EXPECT_NE(std::string(ac_last_error()).find("height"), std::string::npos);
  EXPECT_EQ(ac_document_exists(doc.d, id), 0);

  // Truncation: full length reported, buffer NUL-terminated.
  char small[4];
  size_t len = 0;
  EXPECT_EQ(ac_document_get_string(doc.d, AC_ENTITY_DOCUMENT, "units", small, sizeof small, &len), AC_OK);
  EXPECT_EQ(len, 2u);
  EXPECT_STREQ(small, "mm");
  EXPECT_EQ(ac_document_entity_name(doc.d, AC_ENTITY_DOCUMENT, small, sizeof small, &len), AC_OK);
  EXPECT_EQ(len, 8u);  // "Untitled"
  EXPECT_STREQ(small, "Unt");
  EXPECT_EQ(ac_document_entity_name(doc.d, 999, small, sizeof small, &len), AC_ERR_NOT_FOUND);
}

TEST(DocumentCApi, ListenerAndChangedSince) {
  Doc doc;
  struct Seen {
    std::vector<uint64_t> revs;
  } seen;
  uint64_t token = 0;
  ASSERT_EQ(ac_document_add_listener(
                doc.d, [](void* u, uint64_t rev) { static_cast<Seen*>(u)->revs.push_back(rev); }, &seen, &token),
            AC_OK);
  ac_document_begin(doc.d, "hide");
  ac_document_set_bool(doc.d, AC_ENTITY_DEFAULT_LAYER, "visible", 0);
  ASSERT_EQ(ac_document_commit(doc.d), AC_OK);
  ac_document_remove_listener(doc.d, token);
  ac_document_undo(doc.d);
  EXPECT_EQ(seen.revs, std::vector<uint64_t>{1});

  uint64_t ids[8];
  size_t n = 0;
  int32_t complete = 0;
  ASSERT_EQ(ac_document_changed_since(doc.d, 0, ids, 8, &n, &complete), AC_OK);
  EXPECT_EQ(n, 1u);
  EXPECT_EQ(ids[0], AC_ENTITY_DEFAULT_LAYER);
  EXPECT_EQ(complete, 1);

  size_t count = 0;
  ASSERT_EQ(ac_document_list(doc.d, "layer", ids, 8, &count), AC_OK);
  EXPECT_EQ(count, 1u);
  ASSERT_EQ(ac_document_list(doc.d, nullptr, nullptr, 0, &count), AC_OK);
  EXPECT_EQ(count, 2u);
}

TEST(DocumentCApi, SaveLoadAndBytes) {
  const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/capi_roundtrip.aiocad";
  ac_document* d = nullptr;
  ASSERT_EQ(ac_document_create(&d), AC_OK);
  ASSERT_EQ(ac_document_begin(d, "Add box"), AC_OK);
  uint64_t box = 0;
  ASSERT_EQ(ac_document_create_entity(d, "column", "Crate", &box), AC_OK);
  ASSERT_EQ(ac_document_set_number(d, box, "width", 12.5), AC_OK);
  ASSERT_EQ(ac_document_commit(d), AC_OK);
  EXPECT_EQ(ac_document_is_dirty(d), 1);

  EXPECT_EQ(ac_document_save(d, path.c_str()), AC_OK) << ac_last_error();
  EXPECT_EQ(ac_document_is_dirty(d), 0);
  ac_document* loaded = nullptr;
  ASSERT_EQ(ac_document_load(path.c_str(), &loaded), AC_OK) << ac_last_error();
  double w = 0;
  EXPECT_EQ(ac_document_get_number(loaded, box, "width", &w), AC_OK);
  EXPECT_EQ(w, 12.5);
  EXPECT_EQ(ac_document_is_dirty(loaded), 0);
  EXPECT_EQ(ac_document_can_undo(loaded), 0);  // history isn't saved

  // Bytes: dirty until the caller confirms the write with the token.
  ASSERT_EQ(ac_document_begin(d, "Resize"), AC_OK);
  ASSERT_EQ(ac_document_set_number(d, box, "width", 30.0), AC_OK);
  ASSERT_EQ(ac_document_commit(d), AC_OK);
  ac_bytes* bytes = nullptr;
  uint64_t token = 0;
  ASSERT_EQ(ac_document_serialize(d, &bytes, &token), AC_OK);
  EXPECT_EQ(ac_document_is_dirty(d), 1);
  ac_document* fromBytes = nullptr;
  ASSERT_EQ(ac_document_load_bytes(ac_bytes_data(bytes), ac_bytes_size(bytes), &fromBytes), AC_OK);
  EXPECT_EQ(ac_document_get_number(fromBytes, box, "width", &w), AC_OK);
  EXPECT_EQ(w, 30.0);
  ac_document_mark_saved(d, token);
  EXPECT_EQ(ac_document_is_dirty(d), 0);
  ac_bytes_destroy(bytes);

  // Errors.
  ac_document* none = reinterpret_cast<ac_document*>(1);
  EXPECT_EQ(ac_document_load((path + ".missing").c_str(), &none), AC_ERR_IO);
  EXPECT_EQ(none, nullptr);
  EXPECT_NE(std::string(ac_last_error()).find("Can't open"), std::string::npos);
  const uint8_t junk[] = {'P', 'K', 3, 4, 0, 0};
  EXPECT_EQ(ac_document_load_bytes(junk, sizeof junk, &none), AC_ERR_FORMAT);
  EXPECT_EQ(ac_document_load_bytes(nullptr, 0, &none), AC_ERR_FORMAT);
  EXPECT_EQ(ac_document_save(d, ""), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_document_save(nullptr, path.c_str()), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_document_save(d, (std::string(AIOCAD_TEST_OUTPUT_DIR) + "/no/such/dir/x.aiocad").c_str()),
            AC_ERR_IO);
  EXPECT_EQ(ac_file_schema_version(), 9);

  ac_document_destroy(fromBytes);
  ac_document_destroy(loaded);
  ac_document_destroy(d);
}

// tests/fixtures/one_box.aiocad: the document CI opens at launch for the screenshot checks
// (tools/ci/*_check.sh). tests/fixtures/schema1_one_box.aiocad is the frozen schema 1 copy.
// Regenerate with AIOCAD_WRITE_FIXTURES=1 build/core/tests/aiocad_core_tests --gtest_filter='*Fixture*'.
// What the next start finds if building solids ends the program.
TEST(DocumentCApi, AFileGuardsBuildingSolids) {
  const std::string path = testing::TempDir() + "guard \u00e9.building";
  const std::filesystem::path file = std::u8string(path.begin(), path.end());
  std::filesystem::remove(file);
  ac_document* d = nullptr;
  ASSERT_EQ(ac_document_load((std::string(AIOCAD_FIXTURES_DIR) + "/part/enclosure.aiocad").c_str(), &d), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_part_set_guard(d, path.c_str()), AC_OK);
  EXPECT_FALSE(std::filesystem::exists(file));  // nothing is built yet
  bool seen = false;
  while (ac_part_busy(d, nullptr)) {
    ac_document* copy = nullptr;
    if (!seen && std::filesystem::exists(file) && ac_document_load(path.c_str(), &copy) == AC_OK) {
      size_t all = 0, kept = 0;
      ac_document_list(d, "extrude", nullptr, 0, &all);
      ac_document_list(copy, "extrude", nullptr, 0, &kept);
      EXPECT_EQ(kept, all);
      EXPECT_GT(all, 0u);
      seen = true;
    }
    if (copy) ac_document_destroy(copy);
  }
  EXPECT_TRUE(seen);
  EXPECT_FALSE(std::filesystem::exists(file));
  ac_document_destroy(d);
}

TEST(DocumentCApi, OneBoxFixtureLoads) {
  const std::string path = std::string(AIOCAD_FIXTURES_DIR) + "/one_box.aiocad";
  if (std::getenv("AIOCAD_WRITE_FIXTURES") != nullptr) {
    Doc doc;
    uint64_t layers[4] = {};
    size_t n = 0;
    ASSERT_EQ(ac_document_list(doc.d, "layer", layers, 4, &n), AC_OK);
    ASSERT_EQ(n, 1u);
    uint64_t box = 0;
    ASSERT_EQ(ac_document_begin(doc.d, "Add box"), AC_OK);
    ASSERT_EQ(ac_document_add_box(doc.d, 0, 0, 0, 120, 80, 40, "Box 1", &box), AC_OK);
    ASSERT_EQ(ac_document_set_ref(doc.d, box, "layer", layers[0]), AC_OK);
    ASSERT_EQ(ac_document_commit(doc.d), AC_OK);
    ASSERT_EQ(ac_document_save(doc.d, path.c_str()), AC_OK) << ac_last_error();
  }
  ac_document* d = nullptr;
  ASSERT_EQ(ac_document_load(path.c_str(), &d), AC_OK) << ac_last_error();
  uint64_t boxes[4] = {};
  size_t n = 0;
  ASSERT_EQ(ac_document_list(d, "body", boxes, 4, &n), AC_OK);
  ASSERT_EQ(n, 1u);
  EXPECT_EQ(name(d, boxes[0]), "Box 1");
  size_t len = 0;
  ASSERT_EQ(ac_part_wait_idle(d, 20000), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_part_state(d, nullptr, 0, &len), AC_OK);
  std::string state(len + 1, '\0');
  ASSERT_EQ(ac_part_state(d, state.data(), state.size(), &len), AC_OK);
  EXPECT_NE(state.find("\"bodies\":[" + std::to_string(boxes[0]) + "]"), std::string::npos) << state;
  ac_document_destroy(d);
}

TEST(DocumentCApi, Schema2ValuesAndExpressions) {
  Doc doc;
  uint64_t var = 0, pl = 0, c = 0;
  ASSERT_EQ(ac_document_begin(doc.d, "draw"), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "variable", "wall_t", &var), AC_OK);
  ASSERT_EQ(ac_document_set_string(doc.d, var, "expression", "230 mm"), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "polyline", nullptr, &pl), AC_OK);
  const double xyw[] = {0, 0, 0, 10, 0, 1, 10, 10, 0};
  ASSERT_EQ(ac_document_set_points(doc.d, pl, "vertices", xyw, 3), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "circle", nullptr, &c), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc.d, c, "centre", 5, -2), AC_OK);
  ASSERT_EQ(ac_document_set_expression(doc.d, c, "radius", "wall_t / 2"), AC_OK);
  EXPECT_EQ(ac_document_set_expression(doc.d, c, "radius", "1 +"), AC_ERR_INVALID_ARGUMENT);
  ASSERT_EQ(ac_document_commit(doc.d), AC_OK) << ac_last_error();

  int32_t kind = -1;
  ASSERT_EQ(ac_document_get_kind(doc.d, pl, "vertices", &kind), AC_OK);
  EXPECT_EQ(kind, AC_VALUE_POINTS);
  size_t n = 0;
  ASSERT_EQ(ac_document_get_points(doc.d, pl, "vertices", nullptr, 0, &n), AC_OK);
  ASSERT_EQ(n, 3u);
  std::vector<double> back(9);
  ASSERT_EQ(ac_document_get_points(doc.d, pl, "vertices", back.data(), 3, &n), AC_OK);
  EXPECT_EQ(back, std::vector<double>(xyw, xyw + 9));
  double x = 0, y = 0, r = 0;
  ASSERT_EQ(ac_document_get_point(doc.d, c, "centre", &x, &y), AC_OK);
  EXPECT_EQ(x, 5);
  EXPECT_EQ(y, -2);
  ASSERT_EQ(ac_document_get_number(doc.d, c, "radius", &r), AC_OK);
  EXPECT_EQ(r, 115);
  char buf[64];
  size_t len = 0;
  ASSERT_EQ(ac_document_get_expression(doc.d, c, "radius", buf, sizeof buf, &len), AC_OK);
  EXPECT_STREQ(buf, "wall_t / 2");

  uint64_t sp = 0;
  ASSERT_EQ(ac_document_begin(doc.d, "spline"), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "spline", nullptr, &sp), AC_OK);
  const double knots[] = {0, 0, 0, 0, 2, 2, 2, 2};
  ASSERT_EQ(ac_document_set_numbers(doc.d, sp, "knots", knots, 8), AC_OK);
  ASSERT_EQ(ac_document_commit(doc.d), AC_OK) << ac_last_error();
  double k[8] = {};
  ASSERT_EQ(ac_document_get_numbers(doc.d, sp, "knots", k, 8, &n), AC_OK);
  EXPECT_EQ(k[7], 2);

  // Evaluating field input, with the document's variables and units.
  double v = 0;
  int32_t ld = -1, ad = -1, pos = 0;
  ASSERT_EQ(ac_expr_eval(doc.d, "2*wall_t + 15", AC_EXPECT_LENGTH, &v, &ld, &ad, &pos), AC_OK);
  EXPECT_EQ(v, 475);
  EXPECT_EQ(ld, 1);
  EXPECT_EQ(pos, -1);
  ASSERT_EQ(ac_expr_eval(nullptr, "4'6\"", AC_EXPECT_ANY, &v, &ld, &ad, nullptr), AC_OK);
  EXPECT_DOUBLE_EQ(v, 1371.6);
  EXPECT_EQ(ac_expr_eval(doc.d, "2 * walls", AC_EXPECT_LENGTH, &v, nullptr, nullptr, &pos), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(pos, 4);
  EXPECT_NE(std::string(ac_last_error()).find("unknown variable"), std::string::npos);
  EXPECT_EQ(ac_expr_eval(doc.d, "2 m", AC_EXPECT_ANGLE, &v, nullptr, nullptr, &pos), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_expr_valid_variable_name("wall_t"), 1);
  EXPECT_EQ(ac_expr_valid_variable_name("mm"), 0);
}

TEST(DocumentCApi, Edits) {
  Doc doc;
  uint64_t h = 0, v = 0;
  ASSERT_EQ(ac_document_begin(doc.d, "L"), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "line", nullptr, &h), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "line", nullptr, &v), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc.d, v, "end", 0, 100), AC_OK);
  ASSERT_EQ(ac_document_commit(doc.d), AC_OK);

  uint64_t arc = 0;
  ASSERT_EQ(ac_edit_fillet(doc.d, h, 50, 0, v, 0, 50, 10, &arc), AC_OK) << ac_last_error();
  EXPECT_NE(arc, 0u);
  double x = 0, y = 0;
  ASSERT_EQ(ac_document_get_point(doc.d, h, "start", &x, &y), AC_OK);
  EXPECT_NEAR(x, 10, 1e-9);

  uint64_t ids[2] = {h, v}, out[2] = {};
  size_t n = 0;
  ASSERT_EQ(ac_edit_transform(doc.d, ids, 2, 1, 0, 0, 1, 5, 5, 1, nullptr, out, 2, &n), AC_OK);
  EXPECT_EQ(n, 2u);
  EXPECT_GT(out[0], arc);
  size_t len = 0;
  char label[32];
  ASSERT_EQ(ac_document_undo_label(doc.d, label, sizeof label, &len), AC_OK);
  EXPECT_STREQ(label, "Copy");
  EXPECT_EQ(ac_edit_transform(doc.d, ids, 2, 2, 0, 0, 1, 0, 0, 0, "Stretch", out, 2, &n), AC_ERR_INVALID_ARGUMENT);

  uint64_t o = 0;
  ASSERT_EQ(ac_edit_offset(doc.d, h, 30, 50, 40, &o), AC_OK);  // y = 30, from x = 10 (the fillet)
  ASSERT_EQ(ac_document_get_point(doc.d, o, "start", &x, &y), AC_OK);
  EXPECT_NEAR(y, 30, 1e-9);
  int32_t extended = -1;
  ASSERT_EQ(ac_edit_extend(doc.d, o, &v, 1, 15, 30, &extended), AC_OK);
  EXPECT_EQ(extended, 1);
  ASSERT_EQ(ac_document_get_point(doc.d, o, "start", &x, &y), AC_OK);
  EXPECT_NEAR(x, 0, 1e-9);
  ASSERT_EQ(ac_edit_trim(doc.d, o, &out[1], 1, 2, 30, nullptr, 0, &n), AC_OK) << ac_last_error();
  EXPECT_EQ(n, 1u);  // the copy at x = 5 cuts it
  ASSERT_EQ(ac_document_get_point(doc.d, o, "start", &x, &y), AC_OK);
  EXPECT_NEAR(x, 5, 1e-9);
}

TEST(DocumentCApi, MoreEdits) {
  Doc doc;
  uint64_t h = 0, v = 0, c = 0;
  ASSERT_EQ(ac_document_begin(doc.d, "L"), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "line", nullptr, &h), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "line", nullptr, &v), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "circle", nullptr, &c), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc.d, h, "end", 100, 0), AC_OK);
  ASSERT_EQ(ac_document_set_point(doc.d, v, "end", 0, 100), AC_OK);
  ASSERT_EQ(ac_document_set_number(doc.d, c, "radius", 5), AC_OK);
  ASSERT_EQ(ac_document_commit(doc.d), AC_OK) << ac_last_error();
  uint64_t edge = 0, out[8] = {};
  size_t n = 0, left = 9, cut = 0;
  ASSERT_EQ(ac_edit_chamfer(doc.d, h, 50, 0, v, 0, 50, 10, 20, &edge), AC_OK) << ac_last_error();
  EXPECT_NE(edge, 0u);
  const uint64_t ids[] = {h, edge, v, c};
  ASSERT_EQ(ac_edit_join(doc.d, ids, 4, out, 8, &n, &left), AC_OK) << ac_last_error();
  ASSERT_EQ(n, 1u);
  EXPECT_EQ(left, 1u);
  const uint64_t pl = out[0];
  ASSERT_EQ(ac_edit_chamfer_all(doc.d, pl, 1, 1, &cut, &left), AC_OK) << ac_last_error();
  EXPECT_EQ(cut, 2u);
  EXPECT_EQ(left, 0u);
  ASSERT_EQ(ac_edit_break(doc.d, pl, 50, 0, 50, 0, out, 8, &n), AC_OK) << ac_last_error();
  EXPECT_EQ(n, 2u);
  const double maps[] = {1, 0, 0, 1, 200, 0, 1, 0, 0, 1, 400, 0};
  ASSERT_EQ(ac_edit_array(doc.d, &c, 1, maps, 2, nullptr, out, 8, &n), AC_OK) << ac_last_error();
  EXPECT_EQ(n, 2u);
  EXPECT_EQ(ac_edit_array(doc.d, &c, 1, nullptr, 2, nullptr, out, 8, &n), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_edit_array(doc.d, &c, 1, maps, 20000, nullptr, out, 8, &n), AC_ERR_INVALID_ARGUMENT);
  ASSERT_EQ(ac_document_begin(doc.d, "weight"), AC_OK);
  ASSERT_EQ(ac_document_set_int(doc.d, c, "lineweight", 70), AC_OK);
  ASSERT_EQ(ac_document_commit(doc.d), AC_OK);
  ASSERT_EQ(ac_edit_match(doc.d, c, out, 2, &n), AC_OK) << ac_last_error();
  EXPECT_EQ(n, 2u);
  double box[4], xy[2000];
  ASSERT_EQ(ac_document_outline(doc.d, &c, 1, box, xy, 2000, &n), AC_OK) << ac_last_error();
  EXPECT_EQ(box[0], -5);
  EXPECT_GT(n, 20u);
  EXPECT_TRUE(std::isnan(xy[n - 1]));
}

TEST(DocumentCApi, CopyAndPaste) {
  Doc doc, other;
  uint64_t c = 0, sheet = 0;
  ASSERT_EQ(ac_document_begin(doc.d, "c"), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "circle", nullptr, &c), AC_OK);
  ASSERT_EQ(ac_document_create_entity(doc.d, "sheet", nullptr, &sheet), AC_OK);
  ASSERT_EQ(ac_document_commit(doc.d), AC_OK) << ac_last_error();
  ac_document* clip = nullptr;
  uint64_t out[4] = {};
  size_t n = 0, left = 0;
  const uint64_t ids[] = {c, sheet};
  EXPECT_EQ(ac_clip_copy(doc.d, &sheet, 1, &clip, out, 4, &n, &left), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(clip, nullptr);
  ASSERT_EQ(ac_clip_copy(doc.d, ids, 2, &clip, out, 4, &n, &left), AC_OK) << ac_last_error();
  EXPECT_EQ(n, 1u);
  EXPECT_EQ(out[0], c);
  EXPECT_EQ(left, 1u);
  ASSERT_EQ(ac_clip_paste(other.d, clip, 0, 30, 40, out, 4, &n, &left), AC_OK) << ac_last_error();
  EXPECT_EQ(n, 1u);
  EXPECT_EQ(left, 0u);
  double x = 0, y = 0;
  ASSERT_EQ(ac_document_get_point(other.d, out[0], "centre", &x, &y), AC_OK);
  EXPECT_EQ(x, 30);
  EXPECT_EQ(ac_clip_paste(other.d, clip, 777, 0, 0, out, 4, &n, &left), AC_ERR_NOT_FOUND);
  EXPECT_EQ(ac_clip_paste(clip, clip, 0, 0, 0, out, 4, &n, &left), AC_ERR_INVALID_ARGUMENT);
  ac_document_destroy(clip);
}
