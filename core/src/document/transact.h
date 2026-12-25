// SPDX-License-Identifier: GPL-3.0-or-later
// Changes that are one transaction of their own, or part of the open one.
#pragma once

#include <string>

#include "document/document.h"

namespace aiocad::doc {

template <class F>
auto inTransaction(Document& d, const std::string& label, F&& f) {
  if (d.inTransaction()) return f();
  d.begin(label);
  try {
    auto r = f();
    d.commit();
    return r;
  } catch (...) {
    d.abort();
    throw;
  }
}

}  // namespace aiocad::doc
