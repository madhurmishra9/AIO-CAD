// SPDX-License-Identifier: GPL-3.0-or-later
// Background jobs on a fixed worker pool (ADR-009). A Job runs a work function once, records
// how it ended, and calls a completion function exactly once on the worker thread.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "progress.h"

namespace aiocad::jobs {

class Job;

// Fixed-size worker pool. Jobs run in submission order, several at a time.
class Pool {
 public:
  explicit Pool(size_t threads);
  // Finishes running jobs, cancels queued ones (they complete as cancelled) and joins.
  ~Pool();
  Pool(const Pool&) = delete;
  Pool& operator=(const Pool&) = delete;

  // The process-wide pool: max(2, min(hardware threads - 1, 8)) workers, created on first use.
  static Pool& shared();

  size_t threads() const { return workers_.size(); }
  void submit(std::shared_ptr<Job> job);

 private:
  void workerLoop();

  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::shared_ptr<Job>> queue_;
  bool stopping_ = false;
  std::vector<std::thread> workers_;
};

class Job : public std::enable_shared_from_this<Job> {
 public:
  using Work = std::function<void(Progress&)>;
  // Called once when the job has finished (also when cancelled before it started).
  using Done = std::function<void(Job&)>;

  // Queues `work`. If it throws, the exception is kept and available from error().
  static std::shared_ptr<Job> start(Work work, Done done, Pool& pool = Pool::shared());

  Progress& progress() { return progress_; }
  double fraction() const { return progress_.get(); }
  void cancel() { progress_.cancel(); }
  bool cancelRequested() const { return progress_.cancelled(); }

  bool finished() const;
  // Blocks until the job has finished and its completion function has returned, or the
  // timeout passes. Returns true in the first case.
  bool wait(std::chrono::milliseconds timeout) const;
  void wait() const;
  // The exception the work threw (Error(Cancelled) if it never ran), or null. Valid once finished.
  std::exception_ptr error() const;

 private:
  friend class Pool;
  Job(Work work, Done done) : work_(std::move(work)), done_(std::move(done)) {}
  void run();      // on a worker
  void abandon();  // pool shutting down before the job started

  void finish(std::exception_ptr error);

  Progress progress_;
  Work work_;
  Done done_;
  mutable std::mutex mutex_;
  mutable std::condition_variable cv_;
  bool finished_ = false;  // work done, error_ set
  bool settled_ = false;   // and the completion function has returned
  std::exception_ptr error_;
};

}  // namespace aiocad::jobs
