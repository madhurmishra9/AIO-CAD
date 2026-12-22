// SPDX-License-Identifier: GPL-3.0-or-later
// Progress and cooperative cancellation for long operations (ADR-009). Lock-free; one writer
// (the worker) and any number of readers. Long loops call check() now and then.
#pragma once

#include <algorithm>
#include <atomic>

#include "error.h"

namespace aiocad {

class Progress {
 public:
  // Fraction done in [0, 1]. Never goes backwards; NaN is ignored.
  void set(double fraction) noexcept {
    if (!(fraction >= 0.0)) return;
    fraction = std::min(fraction, 1.0);
    double cur = fraction_.load(std::memory_order_relaxed);
    while (fraction > cur && !fraction_.compare_exchange_weak(cur, fraction, std::memory_order_relaxed)) {
    }
  }
  double get() const noexcept { return fraction_.load(std::memory_order_relaxed); }

  void cancel() noexcept { cancelled_.store(true, std::memory_order_relaxed); }
  bool cancelled() const noexcept { return cancelled_.load(std::memory_order_relaxed); }
  // Throws Error(Cancelled) once cancel() was called.
  void check() const {
    if (cancelled()) throw Error(ErrorKind::Cancelled, "cancelled");
  }

  // set() for the sub-range [from, to] of the whole: part(0.5, 1.0, 0.5) = 0.75.
  void part(double from, double to, double fraction) noexcept { set(from + (to - from) * fraction); }

 private:
  std::atomic<double> fraction_{0.0};
  std::atomic<bool> cancelled_{false};
};

// Convenience for optional progress pointers.
inline void checkCancel(const Progress* p) {
  if (p) p->check();
}
inline void report(Progress* p, double fraction) {
  if (p) p->set(fraction);
}

}  // namespace aiocad
