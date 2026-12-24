// SPDX-License-Identifier: GPL-3.0-or-later
#include "geom/exchange_check.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <vector>

#include "decimal.h"
#include "error.h"

namespace aiocad::geom {

namespace {

constexpr double kMaxNumber = 1e9;      // of a coordinate or size, in the file's unit
constexpr int64_t kMaxCount = 5'000'000;
constexpr size_t kMaxEntities = 3'000'000;

[[noreturn]] void bad(const std::string& m) { throw Error(ErrorKind::Format, m); }
[[noreturn]] void damaged(size_t line, const char* what) {
  bad("the file is damaged: " + std::string(what) + " in line " + std::to_string(line));
}

bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }

double real(std::string_view s) {  // NaN if it isn't a number
  const double v = takeDecimal(s, true);
  return s.empty() ? v : NAN;
}

// STEP's names for what has a place or a size. Others may hold any number (a volume, a price).
bool geometric(std::string_view name) {
  static constexpr std::string_view whole[] = {"CARTESIAN_POINT", "DIRECTION", "VECTOR", "CIRCLE", "ELLIPSE", "HYPERBOLA", "PARABOLA",
                                               "TRIMMED_CURVE", "OFFSET_CURVE_3D", "OFFSET_SURFACE", "PARAMETER_VALUE"};
  if (std::find(std::begin(whole), std::end(whole), name) != std::end(whole)) return true;
  return name.ends_with("_SURFACE") || name.starts_with("B_SPLINE_") || name.starts_with("RATIONAL_B_SPLINE_");
}

}  // namespace

void checkStep(std::string_view s, const Progress* progress) {
  size_t i = s.starts_with("\xEF\xBB\xBF") ? 3 : 0, line = 1;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\r' || s[i] == '\n' || s[i] == '\t')) line += s[i++] == '\n';
  if (!s.substr(i).starts_with("ISO-10303-21")) bad("this isn't a STEP file");
  size_t entities = 0;
  int depth = 0;
  std::string_view name;
  bool matters = false;
  while (i < s.size()) {
    const char c = s[i];
    if (c == '\n') {
      ++i;
      if (++line % 4096 == 0) checkCancel(progress);
    } else if (c == '\'' || c == '"') {
      const size_t from = line;
      for (++i; i < s.size() && s[i] != c; ++i) line += s[i] == '\n';
      if (i++ >= s.size()) damaged(from, "a text without an end");
    } else if (c == '/' && s.substr(i, 2) == "/*") {
      const size_t end = s.find("*/", i + 2);
      if (end == std::string_view::npos) damaged(line, "a remark without an end");
      line += size_t(std::count(s.begin() + ptrdiff_t(i), s.begin() + ptrdiff_t(end), '\n'));
      i = end + 2;
    } else if (c == '#') {
      const size_t from = ++i;
      while (i < s.size() && digit(s[i])) ++i;
      if (i - from > 9) damaged(line, "a number of an object that is too large");
      size_t k = i;
      while (k < s.size() && s[k] == ' ') ++k;
      if (depth == 0 && k < s.size() && s[k] == '=' && ++entities > kMaxEntities) bad("the file is too large: it has more than 3 million objects");
    } else if (letter(c)) {
      const size_t from = i;
      while (i < s.size() && (letter(s[i]) || digit(s[i]))) ++i;
      name = s.substr(from, i - from);
      matters = geometric(name);
    } else if (digit(c) || ((c == '-' || c == '+') && i + 1 < s.size() && (digit(s[i + 1]) || s[i + 1] == '.'))) {
      const size_t from = i++;
      while (i < s.size() && (digit(s[i]) || s[i] == '.' || s[i] == 'E' || s[i] == 'e' ||
                              ((s[i] == '-' || s[i] == '+') && (s[i - 1] == 'E' || s[i - 1] == 'e')))) {
        ++i;
      }
      if (matters) {
        const double v = real(s.substr(from, i - from));
        if (std::isnan(v)) damaged(line, "a number that isn't one");
        if (std::abs(v) > kMaxNumber) damaged(line, "a size that can't be right");
      }
    } else {
      if (c == '(' && ++depth > 100) damaged(line, "too many brackets");
      if (c == ')') depth = std::max(0, depth - 1);
      if (c == ';') depth = 0;
      ++i;
    }
  }
}

namespace {

// Which of an IGES entity's first values are counts or pointers and can't be negative.
int unsignedValues(int type) {
  switch (type) {
    case 106: return 2;
    case 112: case 114: return 4;
    case 126: return 6;
    case 128: return 9;
    case 502: case 402: case 308: return 1;
    case 102: case 141: case 142: case 143: case 144: case 186: case 504: case 508: case 510: case 514: return INT32_MAX;
    default: return 0;
  }
}

// Geometry, subfigures, colours, groups and names. The rest (dimensions, notes, views, tables,
// other properties) becomes null.
bool wanted(int type, int form) {
  return (type >= 100 && type < 200) || (type >= 500 && type < 600) || type == 308 || type == 314 || type == 402 || type == 408 ||
         (type == 406 && form == 15);
}

// What an entity refers to, of the kinds that OCCT follows one after the other. `v`: its values;
// v[0] is its type. Values are the odd lines of the directory.
std::vector<int64_t> pointers(int type, const std::vector<int64_t>& v) {
  std::vector<int64_t> out;
  const auto at = [&](size_t k) { return k < v.size() ? v[k] : 0; };
  const auto some = [&](size_t first, int64_t count, size_t step = 1) {
    for (size_t k = first; count > 0 && k < v.size(); --count, k += step) out.push_back(v[k]);
  };
  switch (type) {
    case 102: some(2, at(1)); break;
    case 108: some(5, 1); break;
    case 118: case 120: some(1, 2); break;
    case 122: some(1, 1); break;
    case 130: some(1, 1), some(5, 1); break;
    case 140: some(5, 1); break;
    case 141: {
      some(3, 1);
      size_t k = 5;
      for (int64_t n = at(4); n > 0 && k < v.size(); --n) {
        const int64_t more = std::max<int64_t>(0, at(k + 2));
        out.push_back(v[k]);
        some(k + 3, more);
        k += 3 + size_t(more);
      }
      break;
    }
    case 142: some(2, 3); break;
    case 143: some(2, 1), some(4, at(3)); break;
    case 144: some(1, 1), some(4, 1 + at(3)); break;
    case 186: some(1, 1), some(4, at(3), 2); break;
    case 308: some(4, at(3)); break;
    case 402: some(2, at(1)); break;
    case 408: some(1, 1); break;
    case 504: some(2, at(1), 5), some(3, at(1), 5), some(5, at(1), 5); break;
    case 508: {
      size_t k = 2;
      for (int64_t n = at(1); n > 0 && k < v.size(); --n) {
        const int64_t more = std::max<int64_t>(0, at(k + 4));
        some(k + 1, 1), some(k + 6, more, 2);
        k += 5 + 2 * size_t(more);
      }
      break;
    }
    case 510: some(1, 1), some(4, at(2)); break;
    case 514: some(2, at(1), 2); break;
    default: break;
  }
  return out;
}

// Is anything part of itself, or are things in each other too deep?
bool circular(const std::vector<std::vector<int>>& to) {
  std::vector<int> depth(to.size(), 0);  // 0: not looked at; -1: on the way; else how deep it goes
  struct At {
    int of;
    size_t next = 0;
    int deepest = 0;
  };
  std::vector<At> way;
  for (int start = 0; start < int(to.size()); ++start) {
    if (depth[size_t(start)] != 0) continue;
    way.push_back({start});
    depth[size_t(start)] = -1;
    while (!way.empty()) {
      At& a = way.back();
      if (a.next < to[size_t(a.of)].size()) {
        const int b = to[size_t(a.of)][a.next++];
        int& d = depth[size_t(b)];
        if (d < 0) return true;
        if (d > 0) {
          a.deepest = std::max(a.deepest, d);
        } else {
          d = -1;
          way.push_back({b});  // `a` is gone
        }
        continue;
      }
      const int d = a.deepest + 1;
      if (d > 100) return true;
      depth[size_t(a.of)] = d;
      way.pop_back();
      if (!way.empty()) way.back().deepest = std::max(way.back().deepest, d);
    }
  }
  return false;
}

int column(std::string_view line, size_t at) {
  int v = 0;
  std::string_view f = line.substr(at, 8);
  while (!f.empty() && f[0] == ' ') f.remove_prefix(1);
  while (!f.empty() && f.back() == ' ') f.remove_suffix(1);
  std::from_chars(f.data(), f.data() + f.size(), v);
  return v;
}

struct Values {
  std::string_view text;
  char separator, end;
  size_t at = 0;
  bool over = false;
  // The next value without the blanks around it; a text ("4Habcd") is empty.
  bool next(std::string_view& out) {
    if (over || at >= text.size()) return false;
    while (at < text.size() && text[at] == ' ') ++at;
    const size_t from = at;
    size_t n = 0;
    while (at < text.size() && digit(text[at]) && at - from < 9) n = n * 10 + size_t(text[at++] - '0');
    const bool string = at > from && at < text.size() && text[at] == 'H';
    if (string) at = std::min(text.size(), at + 1 + n);
    while (at < text.size() && text[at] != separator && text[at] != end) ++at;
    out = string ? std::string_view{} : text.substr(from, at - from);
    while (!out.empty() && out.back() == ' ') out.remove_suffix(1);
    over = at >= text.size() || text[at] == end;
    ++at;
    return true;
  }
};

}  // namespace

std::string checkedIges(std::string_view s, const Progress* progress) {
  // Lines of 80 columns, whose 73rd says which section they are in.
  std::string out;
  out.reserve(s.size() + 16);
  std::string global, values;
  char separator = ',', end = ';';
  char section = 0;
  size_t line = 0, entities = 0;
  int entity = 0;          // whose values these are
  size_t firstLine = 0;
  size_t directory = 0;    // lines of the directory
  size_t pending = 0;      // where in `out` the first line of its current entity is
  std::vector<int> types;  // of the directory's entities; 0: not wanted
  std::vector<std::vector<int>> refers;  // from one to others
  const auto finish = [&] {
    Values v{values, separator, end};
    std::string_view x;
    // Its first value is its type once more.
    const int type = entity > 0 && size_t(entity) <= 2 * types.size() ? types[size_t(entity - 1) / 2] : 0;
    std::vector<int64_t> numbers;
    for (int64_t k = 0; type != 0 && v.next(x); ++k) {
      numbers.push_back(0);
      if (x.empty()) continue;
      int64_t n = 0;
      const std::string_view digits = x[0] == '+' ? x.substr(1) : x;
      const auto r = std::from_chars(digits.data(), digits.data() + digits.size(), n);
      const bool whole = r.ec != std::errc::invalid_argument && r.ptr == digits.data() + digits.size();
      if (k == 0) {
        if (!whole || n != type) damaged(firstLine, "another kind of object than its directory says");
      } else if (whole) {
        if (r.ec != std::errc() || std::abs(n) > kMaxCount) damaged(firstLine, "a count that can't be right");
        numbers.back() = n;
        if (n < 0 && k <= unsignedValues(type)) damaged(firstLine, "a negative count");
      } else if (type < 200 || type >= 500) {
        const double d = real(x);
        if (std::isnan(d)) damaged(firstLine, "a number that isn't one");
        if (std::abs(d) > kMaxNumber) damaged(firstLine, "a size that can't be right");
      }
    }
    for (const int64_t p : pointers(type, numbers)) {
      if (p > 0 && p % 2 == 1 && p <= 2 * int64_t(types.size())) refers[size_t(entity - 1) / 2].push_back(int(p / 2));
    }
    values.clear();
  };
  static constexpr std::string_view kSections = "SGDPT";
  for (size_t i = 0; i < s.size();) {
    size_t e = i;
    while (e < s.size() && s[e] != '\n' && s[e] != '\r') ++e;
    const std::string_view l = s.substr(i, e - i);
    ++line;
    i = e < s.size() && s[e] == '\r' && e + 1 < s.size() && s[e + 1] == '\n' ? e + 2 : e + 1;
    if (line % 4096 == 0) checkCancel(progress);
    if (l.find_first_not_of(" \t\x1a") == std::string_view::npos) continue;
    const size_t k = l.size() >= 74 && l.size() <= 82 ? kSections.find(l[72]) : std::string_view::npos;
    if (k == std::string_view::npos) {
      if (line == 1) bad("this isn't an IGES file");
      damaged(line, "something that isn't laid out as in an IGES file");
    }
    if (section && k < kSections.find(section)) damaged(line, "a section in the wrong place");
    if (l.find('\0') != std::string_view::npos) damaged(line, "something that isn't text");
    const char is = kSections[k];
    if (is != section && is == 'D') {  // the global section is complete: it names the separators
      if (global.starts_with("1H") && global.size() > 3) separator = global[2], global.erase(0, 3);
      const size_t second = global.starts_with(separator) ? 1 : 0;
      if (std::string_view(global).substr(second).starts_with("1H") && global.size() > second + 2) end = global[second + 2];
      if (separator == ' ' || end == ' ' || digit(separator) || digit(end) || separator == end) {
        damaged(line, "separators that can't be right");
      }
    }
    section = is;
    const size_t at = out.size();
    out.append(l);
    out += '\n';
    if (is == 'G') {
      global.append(l.substr(0, 72));
    } else if (is == 'D') {
      if (++directory % 2) {
        pending = at;
        if (++entities > kMaxEntities) bad("the file is too large: it has more than 3 million objects");
      } else {
        const int type = column(std::string_view(out).substr(pending, 72), 0);
        types.push_back(wanted(type, column(l, 32)) ? type : 0);
        refers.emplace_back();
        // What moves it.
        if (const int by = column(std::string_view(out).substr(pending, 72), 48); by > 0) refers.back().push_back(by / 2);
        if (types.back() == 0) out.replace(pending, 8, "       0"), out.replace(at, 8, "       0");
      }
    } else if (is == 'P') {
      const int of = column(l, 64);
      if (of != entity) {
        finish();
        entity = of;
        firstLine = line;
      }
      values.append(l.substr(0, 64));
    }
  }
  finish();
  for (auto& r : refers) std::erase_if(r, [&](int k) { return size_t(k) >= refers.size(); });
  if (circular(refers)) bad("the file is damaged: something in it is a part of itself");
  if (section != 'T' && section != 'P') bad("the file is damaged: its end is missing");
  return out;
}

}  // namespace aiocad::geom
