// SPDX-License-Identifier: GPL-3.0-or-later
// What DXF import and export share (internal to core/src/io/dxf_*.cpp).
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace aiocad::io::dxf {

// $INSUNITS: millimetres per drawing unit, 0 for codes without a length (unitless, or unknown).
double mmPerUnit(int insunits);
// The document's units for a file in these units ("mm", "cm", "m", "in", "ft-in").
std::string documentUnits(int insunits);
// The $INSUNITS a document's units export as (ft-in drawings export in inches).
int insunitsOf(std::string_view documentUnits);

// Built-in line types (doc::lineTypes()) by DXF name, case-insensitive: "DASHED", "HIDDEN2",
// "ACAD_ISO02W100"... nullopt for others. "" for ByLayer and ByBlock.
std::optional<std::string> builtinLineType(std::string_view dxfName);
std::string dxfLineTypeName(std::string_view builtin);  // "dashed" -> "DASHED"

// dxf_raw data starts with a comment group recording where it came from, so export can tell
// whether its coordinates and codes fit the file being written:
//   999
//   AIO-CAD dxf_raw AC1027 25.4
struct RawOrigin {
  std::string version;  // "AC1027"
  double mmPerUnit = 1;
};
std::string rawHeader(const RawOrigin& o);
std::optional<RawOrigin> parseRawHeader(std::string_view value);  // the 999 group's value

// References in dxf_raw data (handle-valued groups: 320-369, 390-399, 480-481, 1005 and a
// DIMSTYLE's 105) are one of:
//   "0"            none
//   "1A2F"         the record kept as the dxf_raw whose `handle` this is
//   "~E42"         AIO-CAD entity 42: a layer, a block (its block record) or a converted entity
//   "~MODEL"       the model space block record
//   "~ROOT"        the named-object dictionary
//   "~GROUPS"      the group dictionary
//   "~STYLE:name"  a text style
//   "~LTYPE:name"  a line type
// Export writes each as the handle it got in the file, or as "0" if it isn't written.
inline constexpr const char* kRefModelSpace = "~MODEL";
inline constexpr const char* kRefRoot = "~ROOT";
inline constexpr const char* kRefGroups = "~GROUPS";
inline constexpr const char* kRefStyle = "~STYLE:";
inline constexpr const char* kRefLineType = "~LTYPE:";
inline std::string entityRef(uint64_t id) { return "~E" + std::to_string(id); }
// The entity of an "~E<id>" reference, 0 if it isn't one.
uint64_t entityOfRef(std::string_view v);
std::string hexHandle(uint32_t h);  // "1A2F"

// "1 item" / "3 items".
// A path or name in UTF-8.
inline std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

inline std::string counted(size_t n, const char* one, const char* many) {
  return std::to_string(n) + " " + (n == 1 ? one : many);
}

bool iequals(std::string_view a, std::string_view b);
bool istartsWith(std::string_view s, std::string_view prefix);

}  // namespace aiocad::io::dxf
