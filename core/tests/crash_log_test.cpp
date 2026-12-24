// SPDX-License-Identifier: GPL-3.0-or-later
// A process that crashes leaves a note of it (M8), and still ends as it would have.
#include <gtest/gtest.h>

#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>

#include "aiocad_core.h"

// A sanitizer handles crashes itself, and stops the process at the first.
#if defined(__SANITIZE_ADDRESS__)
#  define SANITIZED 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#    define SANITIZED 1
#  endif
#endif

namespace {

namespace fs = std::filesystem;

std::string textOf(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}

class CrashLogDeathTest : public ::testing::Test {
 protected:
  void SetUp() override {
#ifdef SANITIZED
    GTEST_SKIP();
#endif
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    fs::remove(log);
  }
  // Test names are ASCII, the path isn't: a user's name may be in it.
  const fs::path log = fs::path(AIOCAD_TEST_OUTPUT_DIR) /
                       (std::u8string(u8"absturz-ü-") + (const char8_t*)::testing::UnitTest::GetInstance()->current_test_info()->name() + u8".log");
  void start() const { ASSERT_EQ(ac_crash_log_start(reinterpret_cast<const char*>(log.u8string().c_str())), AC_OK); }
};

TEST_F(CrashLogDeathTest, MemoryThatIsNotThere) {
  EXPECT_DEATH(
      {
        start();
        // On a thread of its own: on Windows, GoogleTest catches what the test's thread does.
        std::thread([] {
          volatile int* nothing = nullptr;
          *nothing = 1;
        }).join();
      },
      "");
  const std::string text = textOf(log);
  EXPECT_EQ(text.rfind("CRASH ", 0), 0u) << text;
  EXPECT_NE(text.find("aiocad_core_tests"), std::string::npos) << text;  // where it was
  EXPECT_NE(text.find(" + 0x"), std::string::npos) << text;
}

#if !defined(_WIN32)
TEST_F(CrashLogDeathTest, GaveUpAndStillEndsWithThatSignal) {
  EXPECT_EXIT({ start(); std::abort(); }, ::testing::KilledBySignal(SIGABRT), "");
  EXPECT_EQ(textOf(log).rfind("CRASH SIGABRT", 0), 0u) << textOf(log);
}

TEST_F(CrashLogDeathTest, OnceStoppedItSaysNothing) {
  EXPECT_EXIT(
      {
        start();
        ac_crash_log_start("");
        std::raise(SIGSEGV);
      },
      ::testing::KilledBySignal(SIGSEGV), "");
  EXPECT_FALSE(fs::exists(log));
}
#endif

TEST(CrashLog, PathsThatWillNotDo) {
  EXPECT_EQ(ac_crash_log_start(nullptr), AC_ERR_INVALID_ARGUMENT);
  EXPECT_EQ(ac_crash_log_start(std::string(5000, 'x').c_str()), AC_ERR_INVALID_ARGUMENT);
}

}  // namespace
