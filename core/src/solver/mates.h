// SPDX-License-Identifier: GPL-3.0-or-later
// Where the parts of an assembly go so that its mates hold (ADR-024): all together by least squares
// over how each can move and turn, starting from where they are, so that they move little.
#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include "progress.h"

namespace aiocad::solver {

using V3 = std::array<double, 3>;

struct Place {
  V3 at{};
  std::array<double, 4> turn{0, 0, 0, 1};  // a unit quaternion: x, y, z, w
  bool operator==(const Place&) const = default;
};
V3 toWorld(const Place& p, const V3& point);
V3 turned(const Place& p, const V3& direction);

struct MatePart {
  Place place;
  bool fixed = false;
  bool held = false;  // just put there by hand: rather the others move
};

// A flat face with its direction out of the part, or an axis; as the part itself has it.
struct MateSide {
  size_t part = 0;
  V3 point{}, direction{};
};

struct Mate {
  enum class Kind {
    Against,  // faces towards each other, the second `offset` before the first
    Level,    // facing the same way, the second `offset` before the first
    Axis,     // on one line, in the same direction
  } kind = Kind::Against;
  MateSide a, b;
  double offset = 0;
  bool flip = false;  // the second the other way round
};

struct Assembled {
  std::vector<Place> places;  // of a part that didn't have to move, exactly what it was
  std::vector<bool> holds;    // for each mate; one that can't doesn't disturb the others
  std::vector<int> freedom;   // in how many ways each part can still move, alone or with others; -1: not worked out
};

// `size`: about how big the parts are, mm. Throws Error(Cancelled).
Assembled assemble(const std::vector<MatePart>& parts, const std::vector<Mate>& mates, double size, Progress* progress = nullptr);

// Moves `part` so that `point` of it goes towards `to`, as far as the mates let it, all of which hold.
// What it is joined to comes along where it must.
std::vector<Place> pull(const std::vector<MatePart>& parts, const std::vector<Mate>& mates, size_t part, const V3& point,
                        const V3& to, double size, Progress* progress = nullptr);

// How far a mate is from holding: mm, with angles as what they make at `size`.
double misfit(const Mate& mate, const Place& a, const Place& b, double size);

}  // namespace aiocad::solver
