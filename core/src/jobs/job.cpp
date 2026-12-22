// SPDX-License-Identifier: GPL-3.0-or-later
#include "jobs/job.h"

#include <algorithm>

namespace aiocad::jobs {

Pool::Pool(size_t threads) {
  threads = std::max<size_t>(threads, 1);
  workers_.reserve(threads);
  for (size_t i = 0; i < threads; ++i) workers_.emplace_back([this] { workerLoop(); });
}

Pool::~Pool() {
  std::deque<std::shared_ptr<Job>> left;
  {
    std::lock_guard lock(mutex_);
    stopping_ = true;
    left.swap(queue_);
  }
  cv_.notify_all();
  for (auto& job : left) job->abandon();
  for (auto& t : workers_) t.join();
}

Pool& Pool::shared() {
  static Pool pool([] {
    const size_t hw = std::thread::hardware_concurrency();
    return std::max<size_t>(2, std::min<size_t>(hw > 1 ? hw - 1 : 1, 8));
  }());
  return pool;
}

void Pool::submit(std::shared_ptr<Job> job) {
  {
    std::lock_guard lock(mutex_);
    if (!stopping_) {
      queue_.push_back(std::move(job));
      job = nullptr;
    }
  }
  if (job) {
    job->abandon();
    return;
  }
  cv_.notify_one();
}

void Pool::workerLoop() {
  for (;;) {
    std::shared_ptr<Job> job;
    {
      std::unique_lock lock(mutex_);
      cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
      if (queue_.empty()) return;  // stopping
      job = std::move(queue_.front());
      queue_.pop_front();
    }
    job->run();
  }
}

std::shared_ptr<Job> Job::start(Work work, Done done, Pool& pool) {
  std::shared_ptr<Job> job(new Job(std::move(work), std::move(done)));
  pool.submit(job);
  return job;
}

void Job::run() {
  std::exception_ptr error;
  try {
    progress_.check();  // cancelled while queued
    work_(progress_);
    progress_.set(1.0);
  } catch (...) {
    error = std::current_exception();
  }
  finish(error);
}

void Job::abandon() { finish(std::make_exception_ptr(Error(ErrorKind::Cancelled, "cancelled: shutting down"))); }

void Job::finish(std::exception_ptr error) {
  // Release the work first: it may hold references that keep this job's owner alive.
  work_ = nullptr;
  Done done = std::move(done_);
  done_ = nullptr;
  {
    std::lock_guard lock(mutex_);
    error_ = error;
    finished_ = true;  // the completion function sees (and reports) a finished job
  }
  if (done) {
    try {
      done(*this);
    } catch (...) {
      // A completion function must not throw; nothing sensible to do with it here.
    }
  }
  {
    std::lock_guard lock(mutex_);
    settled_ = true;
  }
  cv_.notify_all();
}

bool Job::finished() const {
  std::lock_guard lock(mutex_);
  return finished_;
}

bool Job::wait(std::chrono::milliseconds timeout) const {
  std::unique_lock lock(mutex_);
  return cv_.wait_for(lock, timeout, [this] { return settled_; });
}

void Job::wait() const {
  std::unique_lock lock(mutex_);
  cv_.wait(lock, [this] { return settled_; });
}

std::exception_ptr Job::error() const {
  std::lock_guard lock(mutex_);
  return error_;
}

}  // namespace aiocad::jobs
