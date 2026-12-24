// SPDX-License-Identifier: GPL-3.0-or-later
// Numeric expressions with units, for every numeric field and for document variables (ADR-018).
//
//   1200/2 + 15      4'6"      4' 6-1/2"      2*wall_t + 15 mm      atan2(3, 4)      30 deg
//
// Expressions are pure: no assignments, loops or host calls, so a file can't run code with them.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "error.h"

namespace aiocad::expr {

// A value and its dimension. Lengths are in millimetres (length = 1; areas length = 2, ...),
// angles in degrees (angle = 1). Both zero: a plain number.
struct Quantity {
  double value = 0;
  int length = 0;
  int angle = 0;

  bool plain() const { return length == 0 && angle == 0; }
  bool isLength() const { return length == 1 && angle == 0; }
  bool isAngle() const { return length == 0 && angle == 1; }
  bool operator==(const Quantity&) const = default;
};

// What a field holds; plain numbers typed into it take the field's unit.
enum class Expect { Any, Number, Length, Angle };

// A parse or evaluation error; `position` is the 0-based byte offset of the offending token.
class ExprError : public Error {
 public:
  ExprError(size_t position, const std::string& message)
      : Error(ErrorKind::InvalidArgument, message), position_(position) {}
  size_t position() const noexcept { return position_; }

 private:
  size_t position_;
};

struct Context {
  // Millimetres per document unit: what a bare number means in a length field, and in a sum
  // with a length (`2 m + 300` in a mm document is 2.3 m). For "ft-in" documents this is the
  // inch, as in CAD: a bare 6 is 6".
  double lengthUnit = 1.0;
  // Value of a variable, or nullopt if there is none of that name.
  std::function<std::optional<Quantity>(std::string_view)> variable;
};

constexpr size_t kMaxLength = 4096;
constexpr int kMaxDepth = 64;

// Evaluates `text`. Throws ExprError.
Quantity evaluate(std::string_view text, const Context& ctx = {});

// Evaluates `text` for a field: checks the dimension and gives a plain number the field's unit
// (Length: ctx.lengthUnit; Angle: degrees). Returns millimetres, degrees or the number.
double evaluateFor(std::string_view text, Expect expect, const Context& ctx = {});

// Names of the variables `text` refers to, in order of first use (no evaluation; throws
// ExprError on a syntax error).
std::vector<std::string> variablesIn(std::string_view text);

// `text` with other names for variables; `to` gives the new one, or nothing to leave it.
std::string renameVariables(std::string_view text, const std::function<std::optional<std::string>(std::string_view)>& to);

// True if `name` can name a variable: an identifier that isn't a unit, constant or function.
bool validVariableName(std::string_view name);

// Millimetres per unit for the document "units" setting (mm, cm, m, in, ft-in). Throws on others.
double lengthUnitOf(std::string_view units);

// "length", "angle", "number", "area", or a generic "length^3·angle" description.
std::string describe(const Quantity& q);

}  // namespace aiocad::expr
