#pragma once

#include <stdexcept>
#include <string>

namespace omnicad {

enum class ErrorKind { InvalidArgument, Geometry, Render, Io, Internal };

// The only exception type thrown inside the core. Converted to oc_status at the C ABI.
class Error : public std::runtime_error {
 public:
  Error(ErrorKind kind, const std::string& message) : std::runtime_error(message), kind_(kind) {}
  ErrorKind kind() const noexcept { return kind_; }

 private:
  ErrorKind kind_;
};

}  // namespace omnicad
