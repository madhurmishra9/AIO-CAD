// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdexcept>
#include <string>

namespace aiocad {

enum class ErrorKind {
  InvalidArgument,  // bad input from the caller
  Geometry,         // kernel failure
  Render,
  Io,               // file system
  NotFound,         // no such entity / property
  State,            // call not valid now (e.g. no open transaction)
  Format,           // malformed, unsupported or newer file
  Cancelled,        // job cancelled
  Conflict,         // constraints prevent the edit (doc::RuleError names them)
  Redundant,        // a new constraint says nothing new (doc::RuleError names what implies it)
  Internal
};

// The only exception type thrown inside the core. Converted to ac_status at the C ABI.
class Error : public std::runtime_error {
 public:
  Error(ErrorKind kind, const std::string& message) : std::runtime_error(message), kind_(kind) {}
  ErrorKind kind() const noexcept { return kind_; }

 private:
  ErrorKind kind_;
};

}  // namespace aiocad
