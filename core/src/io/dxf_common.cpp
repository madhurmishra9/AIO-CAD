// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/dxf_common.h"

#include <cstdio>
#include <cstdlib>

namespace aiocad::io::dxf {

bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    char x = a[i], y = b[i];
    if (x >= 'a' && x <= 'z') x = static_cast<char>(x - 32);
    if (y >= 'a' && y <= 'z') y = static_cast<char>(y - 32);
    if (x != y) return false;
  }
  return true;
}

bool istartsWith(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && iequals(s.substr(0, prefix.size()), prefix);
}

double mmPerUnit(int u) {
  switch (u) {
    case 1: return 25.4;            // inches
    case 2: return 304.8;           // feet
    case 3: return 1609344.0;       // miles
    case 4: return 1.0;             // millimetres
    case 5: return 10.0;            // centimetres
    case 6: return 1000.0;          // metres
    case 7: return 1e6;             // kilometres
    case 8: return 25.4e-6;         // microinches
    case 9: return 0.0254;          // mils
    case 10: return 914.4;          // yards
    case 11: return 1e-7;           // angstroms
    case 12: return 1e-6;           // nanometres
    case 13: return 1e-3;           // microns
    case 14: return 100.0;          // decimetres
    case 15: return 1e4;            // decametres
    case 16: return 1e5;            // hectometres
    case 21: return 1200.0 / 3937.0 * 1000.0;  // US survey feet
    default: return 0;              // unitless; gigametres, AU, light years, parsecs
  }
}

std::string documentUnits(int u) {
  switch (u) {
    case 1: case 8: case 9: return "in";
    case 2: case 3: case 10: case 21: return "ft-in";
    case 5: case 14: return "cm";
    case 6: case 7: case 15: case 16: return "m";
    default: return "mm";
  }
}

int insunitsOf(std::string_view units) {
  if (units == "cm") return 5;
  if (units == "m") return 6;
  if (units == "in" || units == "ft-in") return 1;
  return 4;
}

std::optional<std::string> builtinLineType(std::string_view n) {
  if (n.empty() || iequals(n, "BYLAYER") || iequals(n, "BYBLOCK")) return std::string();
  if (iequals(n, "CONTINUOUS")) return std::string("continuous");
  struct Family {
    const char* dxf;
    const char* ours;
  };
  // AutoCAD's acad.lin families: NAME, NAME2 (half size), NAMEX2 (double size).
  static constexpr Family kFamilies[] = {{"DASHED", "dashed"}, {"HIDDEN", "hidden"}, {"CENTER", "center"},
                                         {"PHANTOM", "phantom"}, {"DASHDOT", "dashdot"}, {"DOT", "dotted"}};
  for (const auto& f : kFamilies) {
    if (iequals(n, f.dxf) || iequals(n, std::string(f.dxf) + "2") || iequals(n, std::string(f.dxf) + "X2")) {
      return std::string(f.ours);
    }
  }
  // ISO 128 types in acad.lin.
  struct Iso {
    const char* dxf;
    const char* ours;
  };
  static constexpr Iso kIso[] = {{"ACAD_ISO02W100", "dashed"},  {"ACAD_ISO03W100", "dashed"},
                                 {"ACAD_ISO04W100", "center"},  {"ACAD_ISO05W100", "phantom"},
                                 {"ACAD_ISO07W100", "dotted"},  {"ACAD_ISO08W100", "center"},
                                 {"ACAD_ISO10W100", "dashdot"}, {"ACAD_ISO12W100", "dashdot"}};
  for (const auto& f : kIso) {
    if (iequals(n, f.dxf)) return std::string(f.ours);
  }
  return std::nullopt;
}

std::string dxfLineTypeName(std::string_view builtin) {
  if (builtin == "dotted") return "DOT";
  std::string s(builtin);
  for (char& c : s) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
  }
  return s;
}

std::string rawHeader(const RawOrigin& o) {
  char buf[96];
  std::snprintf(buf, sizeof buf, "AIO-CAD dxf_raw %s %.17g", o.version.c_str(), o.mmPerUnit);
  return buf;
}

std::optional<RawOrigin> parseRawHeader(std::string_view v) {
  constexpr std::string_view kPrefix = "AIO-CAD dxf_raw ";
  if (v.substr(0, kPrefix.size()) != kPrefix) return std::nullopt;
  v.remove_prefix(kPrefix.size());
  const size_t sp = v.find(' ');
  if (sp == std::string_view::npos || sp == 0 || sp > 8) return std::nullopt;
  RawOrigin o;
  o.version = std::string(v.substr(0, sp));
  const std::string num(v.substr(sp + 1));
  char* end = nullptr;
  o.mmPerUnit = std::strtod(num.c_str(), &end);
  if (num.empty() || *end != 0 || !(o.mmPerUnit > 0)) return std::nullopt;
  return o;
}

uint64_t entityOfRef(std::string_view v) {
  if (v.size() < 3 || v.size() > 22 || v.substr(0, 2) != "~E") return 0;
  uint64_t id = 0;
  for (char c : v.substr(2)) {
    if (c < '0' || c > '9' || id > (UINT64_MAX - 9) / 10) return 0;
    id = id * 10 + static_cast<uint64_t>(c - '0');
  }
  return id;
}

std::string hexHandle(uint32_t h) {
  char buf[12];
  std::snprintf(buf, sizeof buf, "%X", static_cast<unsigned>(h));
  return buf;
}

}  // namespace aiocad::io::dxf
