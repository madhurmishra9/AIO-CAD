// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <numbers>

#include "expr/expr.h"

using namespace aiocad::expr;

namespace {

Context vars(std::map<std::string, Quantity, std::less<>> v, double unit = 1.0) {
  Context c;
  c.lengthUnit = unit;
  c.variable = [v = std::move(v)](std::string_view n) -> std::optional<Quantity> {
    auto it = v.find(n);
    if (it == v.end()) return std::nullopt;
    return it->second;
  };
  return c;
}

size_t errorAt(std::string_view text, const Context& ctx = {}) {
  try {
    evaluate(text, ctx);
  } catch (const ExprError& e) {
    return e.position();
  }
  ADD_FAILURE() << "no error for: " << text;
  return std::string::npos;
}

double len(std::string_view text, double unit = 1.0) {
  Context c;
  c.lengthUnit = unit;
  return evaluateFor(text, Expect::Length, c);
}

}  // namespace

TEST(Expr, Arithmetic) {
  EXPECT_EQ(evaluate("1200/2 + 15"), (Quantity{615, 0, 0}));
  EXPECT_EQ(evaluate("2 + 3 * 4").value, 14);
  EXPECT_EQ(evaluate("(2 + 3) * 4").value, 20);
  EXPECT_EQ(evaluate("2^3^2").value, 512);  // right-associative
  EXPECT_EQ(evaluate("-2^2").value, -4);
  EXPECT_EQ(evaluate("--3").value, 3);
  EXPECT_EQ(evaluate("1.5e3").value, 1500);
  EXPECT_EQ(evaluate(".5").value, 0.5);
  EXPECT_DOUBLE_EQ(evaluate("pi").value, std::numbers::pi);
}

TEST(Expr, MetricUnits) {
  EXPECT_EQ(evaluate("15 mm"), (Quantity{15, 1, 0}));
  EXPECT_EQ(evaluate("2.5m").value, 2500);
  EXPECT_EQ(evaluate("3 cm + 4 mm").value, 34);
  EXPECT_EQ(evaluate("(1 + 2) m").value, 3000);
  EXPECT_EQ(evaluate("2 m * 3"), (Quantity{6000, 1, 0}));
  EXPECT_EQ(evaluate("2 m * 3 m"), (Quantity{6e6, 2, 0}));
  EXPECT_EQ(evaluate("6 m^2 / 2 m"), (Quantity{3000, 1, 0}));  // m^2 binds before the division
  EXPECT_EQ(evaluate("m").value, 1000);
}

TEST(Expr, FeetAndInches) {
  EXPECT_DOUBLE_EQ(len("4'6\""), 4 * 304.8 + 6 * 25.4);
  EXPECT_DOUBLE_EQ(len("4' 6\""), 4 * 304.8 + 6 * 25.4);
  EXPECT_DOUBLE_EQ(len("4'-6\""), 4 * 304.8 + 6 * 25.4);
  EXPECT_DOUBLE_EQ(len("4' 6-1/2\""), 4 * 304.8 + 6.5 * 25.4);
  EXPECT_DOUBLE_EQ(len("4' 6 1/2\""), 4 * 304.8 + 6.5 * 25.4);
  EXPECT_DOUBLE_EQ(len("1/2\""), 12.7);
  EXPECT_DOUBLE_EQ(len("9\""), 228.6);
  EXPECT_DOUBLE_EQ(len("20'"), 6096);
  EXPECT_DOUBLE_EQ(len("20 ft + 3 in"), 6096 + 76.2);
  EXPECT_DOUBLE_EQ(len("4' - 6\""), 4 * 304.8 - 6 * 25.4);  // spaced minus: a subtraction
  EXPECT_DOUBLE_EQ(len("2*4'6\""), 2 * (4 * 304.8 + 6 * 25.4));
  EXPECT_DOUBLE_EQ(len("(3+1)'"), 4 * 304.8);
  // A bare number in an ft-in document means inches.
  EXPECT_DOUBLE_EQ(len("6", lengthUnitOf("ft-in")), 152.4);
  EXPECT_DOUBLE_EQ(len("4' + 6", lengthUnitOf("ft-in")), 4 * 304.8 + 6 * 25.4);
}

TEST(Expr, DocumentUnitsForBareNumbers) {
  EXPECT_EQ(len("1200/2 + 15"), 615);
  EXPECT_EQ(len("2.5", lengthUnitOf("m")), 2500);
  EXPECT_EQ(len("2 m + 300"), 2300);  // the plain 300 takes the document unit (mm)
  EXPECT_EQ(len("2 m + 0.3", lengthUnitOf("m")), 2300);
  EXPECT_EQ(len("25 mm", lengthUnitOf("m")), 25);  // explicit units always win
}

TEST(Expr, Angles) {
  EXPECT_EQ(evaluate("30 deg"), (Quantity{30, 0, 1}));
  EXPECT_EQ(evaluate("45°"), (Quantity{45, 0, 1}));
  EXPECT_NEAR(evaluate("pi rad").value, 180, 1e-12);
  EXPECT_NEAR(evaluate("sin(30)").value, 0.5, 1e-15);  // degrees
  EXPECT_NEAR(evaluate("cos(60 deg)").value, 0.5, 1e-15);
  EXPECT_NEAR(evaluate("atan2(1, 1)").value, 45, 1e-12);
  EXPECT_TRUE(evaluate("atan2(3 m, 4 m)").isAngle());
  EXPECT_NEAR(evaluate("asin(1)").value, 90, 1e-12);
  EXPECT_EQ(evaluateFor("90", Expect::Angle), 90);
  EXPECT_EQ(evaluateFor("90 deg + 5", Expect::Angle), 95);
}

TEST(Expr, Functions) {
  EXPECT_EQ(evaluate("sqrt(16)").value, 4);
  EXPECT_EQ(evaluate("sqrt(9 m^2)"), (Quantity{3000, 1, 0}));
  EXPECT_EQ(evaluate("abs(-3 mm)"), (Quantity{3, 1, 0}));
  EXPECT_EQ(evaluate("min(3, 1, 2)").value, 1);
  EXPECT_EQ(evaluate("max(1 m, 900 mm)").value, 1000);
  EXPECT_EQ(evaluate("round(2.5)").value, 3);
  EXPECT_EQ(evaluate("floor(2.7) + ceil(2.1)").value, 5);
  EXPECT_EQ(evaluate("hypot(3 m, 4 m)"), (Quantity{5000, 1, 0}));
}

TEST(Expr, Variables) {
  auto c = vars({{"wall_t", {230, 1, 0}}, {"n", {3, 0, 0}}});
  EXPECT_EQ(evaluate("2*wall_t + 15 mm", c), (Quantity{475, 1, 0}));
  EXPECT_EQ(evaluate("wall_t / n", c).value, 230.0 / 3);
  EXPECT_EQ(evaluate("wall_t/wall_t", c), (Quantity{1, 0, 0}));
  EXPECT_EQ(errorAt("2 * walls", c), 4u);
  EXPECT_EQ(variablesIn("2*wall_t + n - wall_t + sin(x) + 3 m"), (std::vector<std::string>{"wall_t", "n", "x"}));
  EXPECT_TRUE(variablesIn("4'6\" + 2 mm").empty());
  // Powers of units aren't worked out while names are collected, so units can't seem to pile up.
  EXPECT_EQ(variablesIn("a/1m^1/1m^1/1m^0/1m^1/2/1m^1/1m^1/1m^0/1m^1"), (std::vector<std::string>{"a"}));
  EXPECT_TRUE(validVariableName("wall_t"));
  EXPECT_TRUE(validVariableName("_x2"));
  EXPECT_FALSE(validVariableName("m"));
  EXPECT_FALSE(validVariableName("sin"));
  EXPECT_FALSE(validVariableName("pi"));
  EXPECT_FALSE(validVariableName("2x"));
  EXPECT_FALSE(validVariableName("a-b"));
  EXPECT_FALSE(validVariableName(""));
}

TEST(Expr, DimensionErrors) {
  EXPECT_THROW(evaluateFor("2 m * 3 m", Expect::Length), ExprError);
  EXPECT_THROW(evaluateFor("2 m", Expect::Number), ExprError);
  EXPECT_THROW(evaluateFor("2 m", Expect::Angle), ExprError);
  EXPECT_EQ(errorAt("2 m + 30 deg"), 4u);
  EXPECT_EQ(errorAt("2 m + 3 m^2"), 4u);
  EXPECT_EQ(errorAt("sin(2 m)"), 0u);
  EXPECT_EQ(errorAt("sqrt(2 m)"), 0u);
  EXPECT_EQ(errorAt("2 m ^ 0.5"), 4u);
  EXPECT_EQ(errorAt("2 ^ 3 m"), 2u);
  EXPECT_EQ(errorAt("2 m mm"), 4u);
}

TEST(Expr, SyntaxErrorsHavePositions) {
  EXPECT_EQ(errorAt(""), 0u);
  EXPECT_EQ(errorAt("2 +"), 3u);
  EXPECT_EQ(errorAt("(2 + 3"), 6u);
  EXPECT_EQ(errorAt("2 + 3)"), 5u);
  EXPECT_EQ(errorAt("2 $ 3"), 2u);
  EXPECT_EQ(errorAt("2 3"), 2u);
  EXPECT_EQ(errorAt("1 / 0"), 2u);
  EXPECT_EQ(errorAt("1/0\""), 0u);
  EXPECT_EQ(errorAt("foo(2)"), 0u);
  EXPECT_EQ(errorAt("sin"), 0u);
  EXPECT_EQ(errorAt("min()"), 0u);
  EXPECT_EQ(errorAt("atan2(1)"), 0u);
  EXPECT_EQ(errorAt("asin(2)"), 0u);
  EXPECT_EQ(errorAt("sqrt(-1)"), 0u);
  EXPECT_EQ(errorAt("10^400"), 0u);  // overflows to infinity
}

TEST(Expr, Limits) {
  EXPECT_NO_THROW(evaluate(std::string(60, '(') + "1" + std::string(60, ')')));
  EXPECT_THROW(evaluate(std::string(100, '(') + "1" + std::string(100, ')')), ExprError);
  EXPECT_THROW(evaluate(std::string(100, '-') + "1"), ExprError);
  EXPECT_THROW(evaluate(std::string(5000, '1')), ExprError);
  EXPECT_THROW(evaluate("2 m^7"), ExprError);
}

TEST(Expr, UnitsSetting) {
  EXPECT_EQ(lengthUnitOf("mm"), 1);
  EXPECT_EQ(lengthUnitOf("cm"), 10);
  EXPECT_EQ(lengthUnitOf("m"), 1000);
  EXPECT_EQ(lengthUnitOf("in"), 25.4);
  EXPECT_EQ(lengthUnitOf("ft-in"), 25.4);
  EXPECT_THROW(lengthUnitOf("furlong"), aiocad::Error);
  EXPECT_EQ(describe({1, 2, 0}), "area");
  EXPECT_EQ(describe({1, 1, -1}), "quantity of length·angle^-1");
}
