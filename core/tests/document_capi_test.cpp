// SPDX-License-Identifier: GPL-3.0-or-later
// The document through the C ABI, as the Dart bindings use it.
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
  ASSERT_EQ(ac_document_create_entity(doc.d, "box", nullptr, &id), AC_OK);
  EXPECT_EQ(ac_document_set_number(doc.d, id, "width", 55.5), AC_OK);
  double w = 0;
  EXPECT_EQ(ac_document_get_number(doc.d, id, "width", &w), AC_OK);  // pending view
  EXPECT_DOUBLE_EQ(w, 55.5);
  ASSERT_EQ(ac_document_commit(doc.d), AC_OK);
  EXPECT_EQ(ac_document_revision(doc.d), 1u);
  EXPECT_EQ(ac_document_is_dirty(doc.d), 1);
  EXPECT_EQ(name(doc.d, id), "Box 1");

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
  ASSERT_EQ(ac_document_create_entity(doc.d, "box", "A very long box name", &id), AC_OK);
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
  ASSERT_EQ(ac_document_create_entity(d, "box", "Crate", &box), AC_OK);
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
  EXPECT_EQ(ac_file_schema_version(), 1);

  ac_document_destroy(fromBytes);
  ac_document_destroy(loaded);
  ac_document_destroy(d);
}

// tests/fixtures/one_box.aiocad: the document CI opens at launch for the screenshot checks
// (tools/ci/*_check.sh). It must keep loading: it doubles as a schema 1 compatibility file.
// Regenerate with AIOCAD_WRITE_FIXTURES=1 build/core/tests/aiocad_core_tests --gtest_filter='*Fixture*'.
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
    ASSERT_EQ(ac_document_create_entity(doc.d, "box", "Box 1", &box), AC_OK);
    ASSERT_EQ(ac_document_set_ref(doc.d, box, "layer", layers[0]), AC_OK);
    ASSERT_EQ(ac_document_commit(doc.d), AC_OK);
    ASSERT_EQ(ac_document_save(doc.d, path.c_str()), AC_OK) << ac_last_error();
  }
  ac_document* d = nullptr;
  ASSERT_EQ(ac_document_load(path.c_str(), &d), AC_OK) << ac_last_error();
  uint64_t boxes[4] = {};
  size_t n = 0;
  ASSERT_EQ(ac_document_list(d, "box", boxes, 4, &n), AC_OK);
  ASSERT_EQ(n, 1u);
  EXPECT_EQ(name(d, boxes[0]), "Box 1");
  double w = 0;
  EXPECT_EQ(ac_document_get_number(d, boxes[0], "width", &w), AC_OK);
  EXPECT_GT(w, 0);
  ac_document_destroy(d);
}
