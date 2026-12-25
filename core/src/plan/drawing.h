// SPDX-License-Identifier: GPL-3.0-or-later
// Plan symbols (ADR-019): the 2D drawing of plan objects from a built plan. Walls show their
// poché and cut faces (no seams where they join), openings their door leaves and swings or
// window sills and glass, columns their outline, rooms their name and area, plots their
// boundary and setbacks, north arrows the document's north, and the automatic dimensions (one
// item under the document's id). One item per plan object, for
// the renderer, picking, snaps, PDF and DXF.
#pragma once

#include <string>
#include <vector>

#include "draw2d/drawing.h"
#include "draw2d/snap.h"
#include "plan/plan.h"

namespace aiocad::plan {

// A drawn element as an ordinary Draft entity (Plan to Draft): a line, arc, circle, polyline,
// hatch, text or dimension. Its `layer` is still the plan object's; `standardLayer` names the
// layer it goes on in a drawing (A-WALL...). Its colour is explicit (the drawn colour, opaque:
// fills are blended with white as they show), and so are its line type and weight.
struct Converted {
  doc::Entity entity;
  std::string standardLayer;
  EntityId from = 0;  // the plan object (kDocumentEntity for automatic dimensions)
};

struct DrawOptions {
  double tolerance = 0.01;   // chordal error, mm
  double scale = 100;        // drawn at 1:scale: labels are 2.5 mm high there
  std::vector<Converted>* entities = nullptr;  // if set, every element is added here too
};

struct Drawing {
  EntityId id = 0;
  draw2d::Item item;
  draw2d::SnapGeometry snap;
};

// Every plan object in `scene` (walls, openings, columns, rooms, plots, north arrows), drawn
// from `plan` (built from the same scene).
std::vector<Drawing> draw(const draw2d::Scene& scene, const Input& in, const Plan& plan, const DrawOptions& opt);

// An area in the document's units: m² for metric documents, ft² for inch and ft-in ones.
std::string formatArea(double mm2, const std::string& units);

// The colour openings that don't fit are drawn in, dashed.
constexpr uint32_t kProblemColour = 0xD02020FF;

}  // namespace aiocad::plan
