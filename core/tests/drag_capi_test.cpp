// SPDX-License-Identifier: GPL-3.0-or-later
// Dragging constrained geometry over the C ABI.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

#include "aiocad_core.h"

namespace {

struct Seen {
  std::atomic<uint64_t> seq{0};
  std::atomic<int> calls{0};
};

void onSolved(void* user, uint64_t seq) {
  auto* s = static_cast<Seen*>(user);
  ++s->calls;
  s->seq = seq;
}

bool waitFor(const Seen& s, uint64_t seq) {
  for (int i = 0; i < 5000 && s.seq < seq; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  return s.seq == seq;
}

struct DragCApi : ::testing::Test {
  ac_document* d = nullptr;
  uint64_t line = 0, rule = 0;
  void SetUp() override {
    ASSERT_EQ(ac_document_create(&d), AC_OK);
    ASSERT_EQ(ac_document_begin(d, "line"), AC_OK);
    ASSERT_EQ(ac_document_create_entity(d, "line", nullptr, &line), AC_OK);
    ASSERT_EQ(ac_document_set_point(d, line, "start", 0, 0), AC_OK);
    ASSERT_EQ(ac_document_set_point(d, line, "end", 100, 0), AC_OK);
    ASSERT_EQ(ac_document_commit(d), AC_OK);
    EXPECT_EQ(ac_document_is_constrained(d, line), 0);
    ASSERT_EQ(ac_document_begin(d, "horizontal"), AC_OK);
    ASSERT_EQ(ac_document_create_entity(d, "constraint", nullptr, &rule), AC_OK);
    ASSERT_EQ(ac_document_set_string(d, rule, "kind", "horizontal"), AC_OK);
    ASSERT_EQ(ac_document_set_anchors(d, rule, "anchors", std::to_string(line).c_str()), AC_OK) << ac_last_error();
    ASSERT_EQ(ac_document_commit(d), AC_OK) << ac_last_error();
    EXPECT_EQ(ac_document_is_constrained(d, line), 1);
  }
  void TearDown() override { ac_document_destroy(d); }
};

}  // namespace

TEST_F(DragCApi, FollowsThePointerAndApplies) {
  Seen seen;
  ac_drag* g = nullptr;
  ASSERT_EQ(ac_drag_begin(d, line, "end", 0.1, onSolved, &seen, &g), AC_OK);
  uint64_t seq = 0;
  for (int i = 1; i <= 200; ++i) ASSERT_EQ(ac_drag_move(g, 100 + i, i, &seq), AC_OK);
  EXPECT_EQ(seq, 200u);
  ASSERT_TRUE(waitFor(seen, 200));
  EXPECT_LE(seen.calls.load(), 200);
  EXPECT_EQ(ac_drag_status(g), AC_OK);

  size_t n = 0;
  ASSERT_EQ(ac_drag_outline(g, nullptr, 0, &n), AC_OK);
  ASSERT_EQ(n, 6u);
  std::vector<double> xy(n);
  ASSERT_EQ(ac_drag_outline(g, xy.data(), xy.size(), &n), AC_OK);
  EXPECT_NEAR(xy[2], 300, 1e-6);
  EXPECT_NEAR(xy[3], 200, 1e-6);
  EXPECT_NEAR(xy[1], 200, 1e-6);  // still horizontal
  EXPECT_TRUE(std::isnan(xy[4]) && std::isnan(xy[5]));

  EXPECT_EQ(ac_drag_apply(g, nullptr), AC_ERR_STATE);  // no transaction
  size_t changed = 0;
  ASSERT_EQ(ac_document_begin(d, "drag"), AC_OK);
  ASSERT_EQ(ac_drag_apply(g, &changed), AC_OK) << ac_last_error();
  ASSERT_EQ(ac_document_commit(d), AC_OK) << ac_last_error();
  EXPECT_EQ(changed, 1u);
  double x = 0, y = 0;
  ASSERT_EQ(ac_document_get_point(d, line, "end", &x, &y), AC_OK);
  EXPECT_NEAR(x, 300, 1e-6);
  EXPECT_NEAR(y, 200, 1e-6);

  // The document moved on, so this drag's result no longer fits it.
  ASSERT_EQ(ac_document_begin(d, "again"), AC_OK);
  EXPECT_EQ(ac_drag_apply(g, nullptr), AC_ERR_STATE);
  ac_document_abort(d);
  ac_drag_end(g);
}

TEST_F(DragCApi, ReportsWhatCantBeDragged) {
  Seen seen;
  ac_drag* g = nullptr;
  ASSERT_EQ(ac_drag_begin(d, line, "radius", 0.1, onSolved, &seen, &g), AC_OK);
  uint64_t seq = 0;
  ASSERT_EQ(ac_drag_move(g, 1, 1, &seq), AC_OK);
  ASSERT_TRUE(waitFor(seen, 1));  // it answers all the same
  EXPECT_EQ(ac_drag_status(g), AC_ERR_INVALID_ARGUMENT);
  size_t n = 7;
  EXPECT_EQ(ac_drag_outline(g, nullptr, 0, &n), AC_OK);
  EXPECT_EQ(n, 0u);
  EXPECT_EQ(ac_drag_apply(g, nullptr), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_drag_move(g, std::nan(""), 0, &seq), AC_ERR_INVALID_ARGUMENT);
  ac_drag_end(g);
  ac_drag_end(nullptr);
  EXPECT_EQ(ac_drag_begin(d, line, "end", 0, onSolved, &seen, &g), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_drag_begin(nullptr, line, "end", 1, onSolved, &seen, &g), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_drag_move(nullptr, 0, 0, &seq), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_drag_status(nullptr), AC_ERR_INVALID_ARGUMENT);
}

TEST_F(DragCApi, EndsAtAnyMoment) {
  for (int i = 0; i < 100; ++i) {
    Seen seen;
    ac_drag* g = nullptr;
    ASSERT_EQ(ac_drag_begin(d, line, "end", 0.1, onSolved, &seen, &g), AC_OK);
    for (int k = 0; k < i % 5; ++k) ac_drag_move(g, 100 + k, k, nullptr);
    if (i % 3 == 0) std::this_thread::sleep_for(std::chrono::microseconds(50 * (i % 7)));
    ac_drag_end(g);
    const int calls = seen.calls;
    std::this_thread::yield();
    EXPECT_EQ(seen.calls.load(), calls);  // nothing after the end
  }
}
