// SPDX-License-Identifier: GPL-3.0-or-later
// Bridges OCCT progress reporting and user breaks to aiocad::Progress.
#pragma once

#include <Message_ProgressIndicator.hxx>
#include <Message_ProgressScope.hxx>

#include "progress.h"

namespace aiocad::geom {

class OcctProgress : public Message_ProgressIndicator {
 public:
  // What OCCT reports becomes the part [from, to] of `p` (which may be null).
  OcctProgress(Progress* p, double from, double to) : p_(p), from_(from), to_(to) {}
  Standard_Boolean UserBreak() override { return p_ && p_->cancelled(); }
  void Show(const Message_ProgressScope&, const Standard_Boolean) override {
    if (p_ && to_ > from_) p_->part(from_, to_, GetPosition());
  }

 private:
  Progress* p_;
  double from_, to_;
};

}  // namespace aiocad::geom
