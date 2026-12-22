// SPDX-License-Identifier: GPL-3.0-or-later
// The document through the C ABI, as the Dart bindings use it.
#include <gtest/gtest.h>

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
