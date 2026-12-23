// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

#include "solver/sketch.h"

namespace aiocad::solver {

constexpr double kLengthTolerance = 1e-7;  // mm; plus a little for size (see rules.cpp)

void validate(const Sketch& s);                       // throws Error(InvalidArgument)
std::vector<char> holding(const Sketch& s);           // per rule
bool structureHolds(const Sketch& s, double size);    // arcs' ends are on their circles
double measured(const Sketch& s, const SketchRule& r);  // what a rule with a value measures now
double signedAngle(const Sketch& s, const SketchRule& r);
bool isLengthRule(Rule r);
double sizeOf(const Sketch& s);

}  // namespace aiocad::solver
