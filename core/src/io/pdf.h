// SPDX-License-Identifier: GPL-3.0-or-later
// PDF export at scale (M3): one vector page of the drawing, as plotted on paper. The drawing
// is the same draw2d geometry the screen shows (a plan goes through Plan to Draft first), in a
// frame with a title strip (title, scale, scale bar, date, north for plans, "AIO-CAD") and, for
// a plan with rooms, the room schedule beside it. Our own small PDF 1.4 writer: paths, fills,
// line widths in mm, dashes, pictures, Flate compression; no fonts (text is stroked, G22).
//
// The page is built once, in paper mm, and written as PDF, as SVG, or as pixels (PNG, and the
// preview, so that it shows what the file holds).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "document/document.h"
#include "geom2d/geom2d.h"
#include "sheet/part_view.h"

namespace aiocad::io {

struct PdfOptions {
  std::string paper = "A3";  // A0-A4, Letter, Legal, ANSI-B-ANSI-E, or "drawing": as large as it is, without a frame
  bool landscape = true;
  double margin = 10;   // mm, each side, to the frame
  double scale = 100;   // the plot scale 1:scale; 0 fits the drawing to its area
  std::optional<geom2d::Box2> window;  // the model area to plot (mm); default: the drawing's extents
  bool clip = false;    // print nothing outside the window, even where the page has room
  bool centre = true;   // centre it in the area; else its lower-left corner at the area's
  bool monochrome = true;  // black lines, grey fills; else colours, light ones printed dark
  std::string title;    // the title strip's (the document name)
  std::string date;     // printed as given (the app passes the local date)
  bool schedule = true;  // a plan's room schedule beside the drawing
  doc::EntityId floor = 0;  // which floor; 0: the ground floor, or the drawing
  bool tiles = false;       // as many pages as the drawing needs at its scale, without the schedule
  int page = 0;             // which of them the preview and the layout show
  std::string format = "pdf";  // or "svg" or "png", which hold one page
  double dpi = 300;            // of a PNG
};

struct PdfLayout {
  double width = 0, height = 0;  // the paper, mm
  geom2d::Box2 frame, strip, table, area;  // paper mm; table is empty without a schedule
  double scale = 1;              // the 1:scale used (computed when fitting)
  geom2d::Box2 model;            // the model area (mm) the drawing area shows
  geom2d::Box2 clip;             // where the drawing shows: the area, or the window's part of it
  bool empty = true;             // nothing visible to plot
  int cols = 1, rows = 1, page = 0;  // of several pages: which this is, along the rows from the top
};

// Paper sizes, portrait, mm. False for an unknown name.
bool paperSize(const std::string& name, double* width, double* height);
const std::vector<std::string>& paperNames();

// Throws Error(InvalidArgument) for an unknown paper, a margin that leaves no room, or a scale
// out of 1:1-1:100000 (other than 0).
PdfLayout pdfLayout(const doc::Document& d, const PdfOptions& o);
std::vector<uint8_t> pdfBytes(const doc::Document& d, const PdfOptions& o, PdfLayout* layout = nullptr);
// Writes the file atomically. Throws Error(Io) if it can't be written.
PdfLayout exportPdf(const doc::Document& d, const std::string& path, const PdfOptions& o);
// The page as a PNG `widthPx` wide (64-4096), white paper with the drawing, frame and strip.
std::vector<uint8_t> pdfPreviewPng(const doc::Document& d, const PdfOptions& o, int widthPx, PdfLayout* layout = nullptr);

// Options from JSON: {"paper","landscape","margin","scale","window":[x0,y0,x1,y1]|null,
// "clip","centre","monochrome","title","date","schedule","floor"}; missing keys keep their defaults.
// Throws Error(InvalidArgument) on malformed JSON or values of the wrong type.
// Sheets (ADR-022): a page each, drawn as on the screen, true to scale.
struct PdfSheetOptions {
  std::vector<doc::EntityId> sheets;  // in this order; empty: all of them, in theirs
  bool monochrome = false;            // black lines, grey fills
  std::string title;                  // of the file; the document's name
  std::string format = "pdf";         // or "svg" or "png", of one sheet
  double dpi = 300;
};
struct PdfPage {
  doc::EntityId sheet = 0;
  std::string name;
  double width = 0, height = 0;  // mm
};
// `parts`: the views of parts on those sheets.
std::vector<uint8_t> sheetsPdfBytes(const doc::Document& d, const sheet::PartViewsPtr& parts, const PdfSheetOptions& o,
                                    std::vector<PdfPage>* pages = nullptr);
std::vector<PdfPage> exportSheetsPdf(const doc::Document& d, const sheet::PartViewsPtr& parts, const std::string& path,
                                     const PdfSheetOptions& o);
PdfSheetOptions pdfSheetOptionsFromJson(const std::string& json);
std::string pdfPagesJson(const std::vector<PdfPage>& pages);

PdfOptions pdfOptionsFromJson(const std::string& json);
// {"width","height","frame":[..],"strip":[..],"table":[..]|null,"area":[..],"scale","model":[..]|null,"empty"}
std::string pdfLayoutJson(const PdfLayout& l);

}  // namespace aiocad::io
