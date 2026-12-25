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
    EXPECT_EQ(ac_document_create_entity(d, "column", nullptr, &id), AC_OK);
    EXPECT_EQ(ac_document_set_point(d, id, "centre", 500.0 * i, 0), AC_OK);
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
  EXPECT_EQ(ac_document_list(back, "column", nullptr, 0, &count), AC_OK);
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

namespace {

std::string jobReport(ac_job* j) {
  size_t len = 0;
  EXPECT_EQ(ac_job_report(j, nullptr, 0, &len), AC_OK);
  std::string s(len + 1, '\0');
  EXPECT_EQ(ac_job_report(j, s.data(), s.size(), &len), AC_OK);
  s.resize(len);
  return s;
}

size_t countOf(const ac_document* d, const char* type) {
  size_t n = 0;
  EXPECT_EQ(ac_document_list(d, type, nullptr, 0, &n), AC_OK);
  return n;
}

// Runs a DXF job to completion and returns its document (null unless `want` documents).
ac_document* finish(ac_job* job, std::string* report, bool want = true) {
  EXPECT_EQ(ac_job_wait(job, 30000), AC_OK);
  int32_t status = 1;
  EXPECT_EQ(ac_job_status(job, &status), AC_OK);
  EXPECT_EQ(status, AC_OK) << jobError(job);
  *report = jobReport(job);
  ac_document* d = nullptr;
  if (want) EXPECT_EQ(ac_job_take_document(job, &d), AC_OK);
  ac_job_destroy(job);
  return d;
}

}  // namespace

TEST(JobCApi, DxfImportExport) {
  const std::string src = std::string(AIOCAD_FIXTURES_DIR) + "/dxf/full_r2013.dxf";
  ac_job* job = nullptr;
  std::string report;
  ASSERT_EQ(ac_job_import_dxf(src.c_str(), nullptr, nullptr, &job), AC_OK);
  ac_document* d = finish(job, &report);
  ASSERT_NE(d, nullptr);
  EXPECT_NE(report.find("\"version\":\"AC1027\""), std::string::npos) << report;
  EXPECT_NE(report.find("\"converted\":37"), std::string::npos) << report;
  EXPECT_EQ(countOf(d, "circle"), 2u);
  EXPECT_EQ(countOf(d, "dimension"), 8u);
  EXPECT_EQ(ac_document_is_dirty(d), 0);

  const std::string out = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/capi_export_r12.dxf";
  ASSERT_EQ(ac_job_export_dxf(d, out.c_str(), "AC1009", nullptr, 0, nullptr, nullptr, &job), AC_OK);
  finish(job, &report, false);
  EXPECT_NE(report.find("\"version\":\"AC1009\""), std::string::npos) << report;
  ac_document_destroy(d);

  ASSERT_EQ(ac_job_import_dxf(out.c_str(), nullptr, nullptr, &job), AC_OK);
  ac_document* again = finish(job, &report);
  ASSERT_NE(again, nullptr);
  EXPECT_EQ(countOf(again, "circle"), 2u);
  ac_document_destroy(again);
}

TEST(JobCApi, DxfRejectsGarbageAndOtherJobs) {
  const std::string junk = "not a drawing";
  ac_job* job = nullptr;
  ASSERT_EQ(ac_job_import_dxf_bytes(reinterpret_cast<const uint8_t*>(junk.data()), junk.size(), nullptr, nullptr,
                                    &job),
            AC_OK);
  ASSERT_EQ(ac_job_wait(job, 30000), AC_OK);
  int32_t status = AC_OK;
  EXPECT_EQ(ac_job_status(job, &status), AC_OK);
  EXPECT_EQ(status, AC_ERR_FORMAT);
  EXPECT_EQ(jobReport(job), "");
  ac_job_destroy(job);

  ac_document* d = sampleDoc();
  EXPECT_EQ(ac_job_export_dxf(d, "", nullptr, nullptr, 0, nullptr, nullptr, &job), AC_ERR_INVALID_ARGUMENT);
  const std::string out = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/capi_bad_version.dxf";
  ASSERT_EQ(ac_job_export_dxf(d, out.c_str(), "AC1036", nullptr, 0, nullptr, nullptr, &job), AC_OK);
  ASSERT_EQ(ac_job_wait(job, 30000), AC_OK);
  EXPECT_EQ(ac_job_status(job, &status), AC_OK);
  EXPECT_EQ(status, AC_ERR_INVALID_ARGUMENT);
  ac_job_destroy(job);

  ASSERT_EQ(ac_job_serialize(d, nullptr, nullptr, &job), AC_OK);
  ASSERT_EQ(ac_job_wait(job, 30000), AC_OK);
  size_t len = 0;
  EXPECT_EQ(ac_job_report(job, nullptr, 0, &len), AC_ERR_STATE);
  ac_job_destroy(job);
  ac_document_destroy(d);
}

TEST(JobCApi, Thumbnail) {
  const std::string path = std::string(AIOCAD_TEST_OUTPUT_DIR) + "/thumb_job.aiocad";
  ac_document* d = sampleDoc();
  ASSERT_EQ(ac_document_save(d, path.c_str()), AC_OK);
  ac_document_destroy(d);
  ac_job* job = nullptr;
  ASSERT_EQ(ac_job_thumbnail(path.c_str(), nullptr, nullptr, &job), AC_OK);
  ASSERT_EQ(ac_job_wait(job, 30000), AC_OK);
  ac_bytes* bytes = nullptr;
  uint64_t token = 1;
  ASSERT_EQ(ac_job_take_bytes(job, &bytes, &token), AC_OK);
  EXPECT_EQ(token, 0u);
  ASSERT_GT(ac_bytes_size(bytes), 8u);
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(ac_bytes_data(bytes)) + 1, 3), "PNG");
  ac_bytes_destroy(bytes);
  ac_job_destroy(job);

  ASSERT_EQ(ac_job_thumbnail("/nonexistent/x.aiocad", nullptr, nullptr, &job), AC_OK);
  ASSERT_EQ(ac_job_wait(job, 30000), AC_OK);
  int32_t status = AC_OK;
  EXPECT_EQ(ac_job_status(job, &status), AC_OK);
  EXPECT_EQ(status, AC_ERR_IO);
  ac_job_destroy(job);
}
