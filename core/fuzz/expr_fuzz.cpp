// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzzes the expression parser (ADR-018): any input either evaluates to a finite value or throws
// ExprError with a position inside the input; variablesIn agrees with evaluate on syntax.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "expr/expr.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  aiocad::expr::Context ctx;
  ctx.lengthUnit = 25.4;
  ctx.variable = [](std::string_view n) -> std::optional<aiocad::expr::Quantity> {
    if (n == "a") return aiocad::expr::Quantity{230, 1, 0};
    if (n == "b") return aiocad::expr::Quantity{2, 0, 0};
    return std::nullopt;
  };
  bool syntaxOk = true;
  try {
    (void)aiocad::expr::variablesIn(text);
  } catch (const aiocad::expr::ExprError& e) {
    syntaxOk = false;
    if (e.position() > size) __builtin_trap();
  }
  try {
    const auto q = aiocad::expr::evaluate(text, ctx);
    if (!std::isfinite(q.value) || !syntaxOk) __builtin_trap();
  } catch (const aiocad::expr::ExprError& e) {
    if (e.position() > size) __builtin_trap();
  }
  return 0;
}
