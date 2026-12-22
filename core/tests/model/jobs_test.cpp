// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <chrono>
#include <future>
#include <thread>
#include <vector>

#include "error.h"
#include "jobs/job.h"

using namespace aiocad;
using namespace aiocad::jobs;
using namespace std::chrono_literals;

namespace {

ErrorKind kindOf(const std::exception_ptr& e) {
  try {
    std::rethrow_exception(e);
  } catch (const Error& err) {
    return err.kind();
  } catch (...) {
  }
  return ErrorKind::Internal;
}

}  // namespace

TEST(Progress, MonotonicAndClamped) {
  Progress p;
  p.set(0.5);
  p.set(0.2);
  EXPECT_EQ(p.get(), 0.5);
  p.set(std::nan(""));
  p.set(-1);
  EXPECT_EQ(p.get(), 0.5);
  p.set(7);
  EXPECT_EQ(p.get(), 1.0);
  Progress q;
  q.part(0.5, 1.0, 0.5);
  EXPECT_EQ(q.get(), 0.75);
  EXPECT_NO_THROW(q.check());
  q.cancel();
  EXPECT_THROW(q.check(), Error);
}

TEST(Jobs, RunsAndReportsCompletionOnce) {
  Pool pool(2);
  std::atomic<int> done{0};
  auto job = Job::start([](Progress& p) { p.set(0.5); }, [&](Job& j) {
    EXPECT_TRUE(j.finished());
    ++done;
  }, pool);
  EXPECT_TRUE(job->wait(10s));
  EXPECT_EQ(done.load(), 1);
  EXPECT_EQ(job->error(), nullptr);
  EXPECT_EQ(job->fraction(), 1.0);
}

TEST(Jobs, ErrorsAreKept) {
  Pool pool(1);
  auto job = Job::start([](Progress&) { throw Error(ErrorKind::Io, "disk full"); }, nullptr, pool);
  job->wait();
  ASSERT_NE(job->error(), nullptr);
  EXPECT_EQ(kindOf(job->error()), ErrorKind::Io);
}

TEST(Jobs, CooperativeCancel) {
  Pool pool(1);
  std::promise<void> started;
  auto job = Job::start([&](Progress& p) {
    started.set_value();
    for (;;) {
      p.check();
      std::this_thread::sleep_for(1ms);
    }
  }, nullptr, pool);
  started.get_future().wait();
  EXPECT_FALSE(job->wait(20ms));
  job->cancel();
  EXPECT_TRUE(job->wait(10s));
  EXPECT_EQ(kindOf(job->error()), ErrorKind::Cancelled);
}

TEST(Jobs, CancelWhileQueuedSkipsTheWork) {
  Pool pool(1);
  std::promise<void> release;
  auto blocker = Job::start([f = release.get_future().share()](Progress&) { f.wait(); }, nullptr, pool);
  std::atomic<bool> ran{false};
  std::atomic<int> done{0};
  auto queued = Job::start([&](Progress&) { ran = true; }, [&](Job&) { ++done; }, pool);
  queued->cancel();
  release.set_value();
  EXPECT_TRUE(queued->wait(10s));
  EXPECT_FALSE(ran.load());
  EXPECT_EQ(done.load(), 1);
  EXPECT_EQ(kindOf(queued->error()), ErrorKind::Cancelled);
  blocker->wait();
}

TEST(Jobs, PoolShutdownFinishesQueuedJobsAsCancelled) {
  std::vector<std::shared_ptr<Job>> all;
  std::atomic<int> done{0};
  std::promise<void> release, started;
  {
    Pool pool(1);
    all.push_back(Job::start([&started, f = release.get_future().share()](Progress&) {
      started.set_value();
      f.wait();
    }, [&](Job&) { ++done; }, pool));
    started.get_future().wait();  // the worker is busy, so the rest stay queued
    for (int i = 0; i < 5; ++i) all.push_back(Job::start([](Progress&) {}, [&](Job&) { ++done; }, pool));
    std::thread([&] {
      std::this_thread::sleep_for(20ms);
      release.set_value();
    }).detach();
  }  // ~Pool: queued jobs abandoned, the running one finishes
  EXPECT_EQ(done.load(), 6);
  for (auto& j : all) EXPECT_TRUE(j->finished());
  EXPECT_EQ(all[0]->error(), nullptr);
  for (size_t i = 1; i < all.size(); ++i) EXPECT_EQ(kindOf(all[i]->error()), ErrorKind::Cancelled);
}

TEST(Jobs, ManyConcurrentJobs) {
  Pool pool(4);
  std::atomic<int> sum{0}, done{0};
  std::vector<std::shared_ptr<Job>> all;
  for (int i = 1; i <= 200; ++i) {
    all.push_back(Job::start([&sum, i](Progress& p) {
      sum += i;
      p.set(0.5);
    }, [&](Job&) { ++done; }, pool));
  }
  for (auto& j : all) j->wait();
  EXPECT_EQ(sum.load(), 200 * 201 / 2);
  EXPECT_EQ(done.load(), 200);
  EXPECT_GE(Pool::shared().threads(), 2u);
}
