// SPDX-License-Identifier: GPL-3.0-or-later
// DXF import and export through libdxfrw (ADR-016).
//
// Import maps what AIO-CAD models (lines, circles, arcs, ellipses, splines, polylines, points,
// text, dimensions, blocks and inserts, layers and line types) to document entities. Some other
// entities (hatches, solids, leaders, ray/xline, attribute definitions, ordinate and arc-length
// dimensions...) are kept verbatim as `dxf_raw` entities: not shown or edited, but written back on
// export. The rest is left out. The report says what was converted, kept and left out.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "document/document.h"
#include "sheet/part_view.h"

namespace aiocad::io {

struct DxfReport {
  std::string version;                       // "AC1027"...
  size_t converted = 0;                      // entities that became AIO-CAD entities
  std::map<std::string, size_t> kept;        // record type -> count kept as dxf_raw (not shown)
  std::map<std::string, size_t> leftOut;     // record type -> count not imported / not exported
  std::vector<std::string> notes;            // other things worth telling the user
  std::string toJson() const;
};

struct DxfImport {
  std::unique_ptr<doc::Document> document;
  DxfReport report;
};

// Throws Error(Format) if the bytes aren't a DXF file libdxfrw can read.
DxfImport importDxf(std::string_view bytes);
// UTF-8 path. If all pictures the drawing shows are in its folder (PNG or JPEG), they are read too;
// else they stay kept data.
DxfImport importDxfFile(const std::string& path);
// DWG R13-R2018 (and the older formats libdxfrw reads) through libdxfrw's DWG reader (ADR-005):
// the same entities as DXF. What it doesn't model (entities, objects and data sections) is left
// out, and the report lists it: DWG keeps no raw data (dwg_raw is reserved).
// Throws Error(Format) if the bytes aren't a DWG file libdxfrw can read.
DxfImport importDwg(std::string_view bytes);
DxfImport importDwgFile(const std::string& path);

// What sheets (ADR-022) need to be written: each becomes a layout.
struct SheetExport {
  sheet::PartViewsPtr parts;  // null: views of parts are written empty
  std::string title;          // what "{document}" in a title block stands for
  // Pictures are files of their own in DXF: written beside it, named by their contents. Else, or in
  // R12, they are left out.
  bool pictures = false;
};

// "AC1032" (R2018), "AC1027" (R2013, the default), "AC1024", "AC1021", "AC1018", "AC1015" or "AC1009" (R12).
// Throws Error(InvalidArgument) for another version, Error(Io) if the file can't be written.
// The file is replaced atomically.
DxfReport exportDxf(const doc::Document& d, const std::string& path, const std::string& version = "AC1027",
                    const SheetExport& sheets = {});

// DWG through libdxfrw's DWG writer (experimental, ADR-005): "AC1032" (R2018), "AC1027" (R2013,
// the default), "AC1024", "AC1021", "AC1018" or "AC1015" (R2000). The same entities as DXF;
// data kept from an imported DXF file (dxf_raw) isn't written, except its line types and styles.
// Sheets are left out: libdxfrw's writer doesn't tie a block to its layout.
DxfReport exportDwg(const doc::Document& d, const std::string& path, const std::string& version = "AC1027");

constexpr size_t kMaxDxfBytes = size_t(512) << 20;

}  // namespace aiocad::io
