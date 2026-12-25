// SPDX-License-Identifier: GPL-3.0-or-later
// Decimal numbers in other programs' files: quick, whatever the locale, and right to the last digit
// or two of a double. (std::from_chars doesn't do doubles on every platform's library yet.)
#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>

namespace aiocad {

// The number that `s` begins with ("-1.5E3"), taken off it. `d`: Fortran's D may stand for the E.
// NaN, with `s` as it was, if there is none. Too large: infinite.
inline double takeDecimal(std::string_view& s, bool d = false) {
  size_t i = 0;
  const bool minus = i < s.size() && s[i] == '-';
  if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
  uint64_t digits = 0;
  int64_t power = 0;
  bool any = false, point = false;
  for (; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '.' && !point) {
      point = true;
    } else if (c >= '0' && c <= '9') {
      any = true;
      if (digits < 100'000'000'000'000'000u) {
        digits = digits * 10 + uint64_t(c - '0');
        power -= point;
      } else {
        power += !point;  // more digits than a double holds
      }
    } else {
      break;
    }
  }
  if (!any) return std::numeric_limits<double>::quiet_NaN();
  if (i < s.size() && (s[i] == 'E' || s[i] == 'e' || (d && (s[i] == 'D' || s[i] == 'd')))) {
    size_t k = i + 1;
    const bool down = k < s.size() && s[k] == '-';
    if (k < s.size() && (s[k] == '-' || s[k] == '+')) ++k;
    if (k < s.size() && s[k] >= '0' && s[k] <= '9') {
      int64_t e = 0;
      for (; k < s.size() && s[k] >= '0' && s[k] <= '9'; ++k) e = e < 100000 ? e * 10 + (s[k] - '0') : e;
      power += down ? -e : e;
      i = k;
    }
  }
  s.remove_prefix(i);
  double v = double(digits);
  if (digits != 0 && power != 0) {
    static constexpr double kTens[] = {1,    1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
                                       1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    if (power > 0) {
      v = power <= 22 ? v * kTens[power] : power > 400 ? std::numeric_limits<double>::infinity() : v * std::pow(10.0, double(power));
    } else {
      v = power >= -22 ? v / kTens[-power] : power < -400 ? 0 : power < -300 ? v / 1e300 / std::pow(10.0, double(-power - 300)) : v / std::pow(10.0, double(-power));
    }
  }
  return minus ? -v : v;
}

}  // namespace aiocad
