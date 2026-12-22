// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include "aiocad_core.h"

namespace {

struct Calls {
  std::atomic<int> count{0};
  std::atomic<int32_t> status{1};
};

void onDone(void* user, int32_t status) {
  auto* c = static_cast<Calls*>(user);
  c->status = status;
  ++c->count;
}

std::string jobError(ac_job* j) {
  size_t len = 0;
  EXPECT_EQ(ac_job_error(j, nullptr, 0, &len), AC_OK);
  std::string s(len + 1, '\0');
  EXPECT_EQ(ac_job_error(j, s.data(), s.size(), &len), AC_OK);
  s.resize(len);
  return s;
}

ac_document* sampleDoc() {
  ac_document* d = nullptr;
  EXPECT_EQ(ac_document_create(&d), AC_OK);
  EXPECT_EQ(ac_document_begin(d, "boxes"), AC_OK);
  for (int i = 0; i < 50; ++i) {
    uint64_t id = 0;
    EXPECT_EQ(ac_document_create_entity(d, "box", nullptr, &id), AC_OK);
    EXPECT_EQ(ac_document_set_number(d, id, "x", 10.0 * i), AC_OK);
  }
  EXPECT_EQ(ac_document_commit(d), AC_OK);
  return d;
}

}  // namespace

TEST(JobCApi, SaveThenLoad) {
  const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/job_roundtrip.aiocad";
  ac_document* d = sampleDoc();
  Calls saved;
  ac_job* job = nullptr;
  ASSERT_EQ(ac_job_save(d, path.c_str(), onDone, &saved, &job), AC_OK);
  ac_document_destroy(d);  // the job keeps the document alive
  ASSERT_EQ(ac_job_wait(job, -1), AC_OK);
  EXPECT_EQ(saved.count.load(), 1);
  EXPECT_EQ(saved.status.load(), AC_OK);
  int32_t status = 1;
  EXPECT_EQ(ac_job_status(job, &status), AC_OK);
  EXPECT_EQ(status, AC_OK);
  EXPECT_EQ(ac_job_progress(job), 1.0);
  EXPECT_EQ(jobError(job), "");
  EXPECT_EQ(ac_job_is_finished(job), 1);
  ac_document* none = nullptr;
  EXPECT_EQ(ac_job_take_document(job, &none), AC_ERR_STATE);  // not a load job
  ac_job_destroy(job);

  Calls loaded;
  ASSERT_EQ(ac_job_load(path.c_str(), onDone, &loaded, &job), AC_OK);
  ASSERT_EQ(ac_job_wait(job, 10000), AC_OK);
  EXPECT_EQ(loaded.status.load(), AC_OK);
  ac_document* back = nullptr;
  ASSERT_EQ(ac_job_take_document(job, &back), AC_OK);
  EXPECT_EQ(ac_job_take_document(job, &none), AC_ERR_STATE);  // once only
  size_t count = 0;
  EXPECT_EQ(ac_document_list(back, "box", nullptr, 0, &count), AC_OK);
  EXPECT_EQ(count, 50u);
  EXPECT_EQ(ac_document_is_dirty(back), 0);
  ac_document_destroy(back);
  ac_job_destroy(job);
}

TEST(JobCApi, SerializeAndLoadBytes) {
  ac_document* d = sampleDoc();
  Calls c;
  ac_job* job = nullptr;
  ASSERT_EQ(ac_job_serialize(d, onDone, &c, &job), AC_OK);
  ASSERT_EQ(ac_job_wait(job, -1), AC_OK);
  ac_bytes* bytes = nullptr;
  uint64_t token = 0;
  ASSERT_EQ(ac_job_take_bytes(job, &bytes, &token), AC_OK);
  ac_job_destroy(job);
  EXPECT_EQ(ac_document_is_dirty(d), 1);
  ac_document_mark_saved(d, token);
  EXPECT_EQ(ac_document_is_dirty(d), 0);

  Calls c2;
  ASSERT_EQ(ac_job_load_bytes(ac_bytes_data(bytes), ac_bytes_size(bytes), onDone, &c2, &job), AC_OK);
  ac_bytes_destroy(bytes);  // copied by the job
  ASSERT_EQ(ac_job_wait(job, -1), AC_OK);
  ac_document* back = nullptr;
  ASSERT_EQ(ac_job_take_document(job, &back), AC_OK);
  ac_document_destroy(back);
  ac_job_destroy(job);
  ac_document_destroy(d);
}

TEST(JobCApi, FailuresAndCancel) {
  Calls c;
  ac_job* job = nullptr;
  ASSERT_EQ(ac_job_load("/nonexistent/dir/x.aiocad", onDone, &c, &job), AC_OK);
  ASSERT_EQ(ac_job_wait(job, -1), AC_OK);
  EXPECT_EQ(c.status.load(), AC_ERR_IO);
  int32_t status = 0;
  EXPECT_EQ(ac_job_status(job, &status), AC_OK);
  EXPECT_EQ(status, AC_ERR_IO);
  EXPECT_NE(jobError(job).find("Can't open"), std::string::npos);
  ac_document* none = nullptr;
  EXPECT_EQ(ac_job_take_document(job, &none), AC_ERR_STATE);
  ac_job_destroy(job);

  const uint8_t junk[] = {1, 2, 3};
  Calls bad;
  ASSERT_EQ(ac_job_load_bytes(junk, sizeof junk, onDone, &bad, &job), AC_OK);
  ASSERT_EQ(ac_job_wait(job, -1), AC_OK);
  EXPECT_EQ(bad.status.load(), AC_ERR_FORMAT);
  ac_job_destroy(job);

  // Cancel: a job cancelled at once ends cancelled or (if it already ran) OK; never anything else.
  ac_document* d = sampleDoc();
  for (int i = 0; i < 20; ++i) {
    Calls cc;
    ASSERT_EQ(ac_job_serialize(d, onDone, &cc, &job), AC_OK);
    ac_job_cancel(job);
    ASSERT_EQ(ac_job_wait(job, -1), AC_OK);
    EXPECT_EQ(cc.count.load(), 1);
    EXPECT_TRUE(cc.status == AC_ERR_CANCELLED || cc.status == AC_OK) << cc.status;
    ac_job_destroy(job);
  }
  // Destroying a running handle still calls back.
  Calls late;
  ASSERT_EQ(ac_job_serialize(d, onDone, &late, &job), AC_OK);
  ac_job_destroy(job);
  for (int i = 0; i < 1000 && late.count == 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_EQ(late.count.load(), 1);
  ac_document_destroy(d);

  EXPECT_EQ(ac_job_save(nullptr, "x", nullptr, nullptr, &job), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_job_load("", nullptr, nullptr, &job), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_job_wait(nullptr, 0), AC_ERR_INVALID_ARGUMENT);
}
