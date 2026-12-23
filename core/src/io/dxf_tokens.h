// SPDX-License-Identifier: GPL-3.0-or-later
// A DXF group-code reader for lossless passthrough (ADR-016). libdxfrw reads what AIO-CAD
// models; this keeps the exact groups of everything else, so it can be written back unchanged.
// Handles ASCII and binary DXF. Strings come out as UTF-8 (converted from $DWGCODEPAGE before
// R2007); every other value keeps its ASCII DXF spelling (binary values are formatted).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace aiocad::io::dxf {

struct Group {
  int code = 0;
  std::string value;
  bool operator==(const Group&) const = default;
};

// One record (a code-0 group and what follows) of the CLASSES, TABLES, BLOCKS, ENTITIES or
// OBJECTS section. A POLYLINE's VERTEX and SEQEND records, and an INSERT's ATTRIB and SEQEND
// records, belong to it: they are in `groups` with their own code-0 groups.
struct Record {
  std::string type;   // "LINE", "BLOCK", "LTYPE", "TABLE", "CLASS", "DICTIONARY"...
  std::string section;  // "CLASSES", "TABLES", "BLOCKS", "ENTITIES" or "OBJECTS"
  std::string block;  // BLOCKS only: the name of the block it is in (BLOCK records: their own)
  std::string name;   // TABLES: the entry's name (a TABLE's: the table's); CLASSES: the record name
  uint32_t handle = 0;  // code 5 (a DIMSTYLE's 105), 0 if none
  std::vector<Group> groups;  // after the record's own code-0 group
};

struct Tokens {
  std::string version;   // $ACADVER, e.g. "AC1027"
  std::string codepage;  // $DWGCODEPAGE
  bool binary = false;
  std::vector<Record> records;  // file order
};

struct Limits {
  size_t maxRecords = 2'000'000;
  size_t maxGroups = 50'000'000;
};

// Throws Error(Format) if the bytes aren't a DXF file, or it is truncated or too large.
Tokens tokenize(std::string_view bytes, const Limits& limits = {});

// What kind of value a group code holds (the DXF reference's ranges).
enum class ValueType { String, Handle, Binary, Double, Int16, Int32, Int64, Bool };
ValueType valueType(int code);

// The `data` of a dxf_raw entity: one "code\nvalue\n" pair per group. Newlines in values are
// caret-encoded (^J), as in DXF.
std::string serialize(const std::vector<Group>& groups);
// Throws Error(Format) on malformed data.
std::vector<Group> parse(std::string_view data);

uint32_t parseHandle(std::string_view hex);  // 0 if not a handle
std::string validUtf8(std::string s);         // invalid bytes become '?'
std::string trimmed(std::string_view s);      // without surrounding spaces, tabs and CRs

}  // namespace aiocad::io::dxf
