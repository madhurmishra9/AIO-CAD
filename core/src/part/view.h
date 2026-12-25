// SPDX-License-Identifier: GPL-3.0-or-later
// Draws solids as lines, for drawing sheets (ADR-022): their edges and the outlines of their curved
// faces, cut where they cross on paper. A piece is hidden if the solids' triangles lie before it on
// all sides.
#pragma once

#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "document/sheets.h"
#include "part/solid.h"
#include "progress.h"
#include "sheet/part_view.h"

namespace aiocad::part {

struct ViewBody {
  EntityId id = 0;
  SolidPtr solid;
};

// One thread at a time, the one that builds the solids. Keeps the latest results.
class Views {
 public:
  Views();
  ~Views();
  // `cut`: a section, with the part of the solids that is before that depth away.
  // Throws Error(Cancelled).
  sheet::PartViewPtr draw(const std::vector<ViewBody>& bodies, const doc::Axes& axes, std::optional<double> cut,
                          Progress* progress = nullptr);
  // What a reference means in such a view. nullopt: it is gone, or can't be told apart.
  std::optional<sheet::Target> find(const std::vector<ViewBody>& bodies, const doc::Axes& axes,
                                    std::optional<double> cut, const doc::ShapeRef& ref);
  // How many views were drawn anew, for tests.
  size_t drawn() const { return drawn_; }

 private:
  struct Model;
  struct Drawn {
    std::vector<ViewBody> bodies;
    doc::Numbers axes;
    std::optional<double> cut;
    sheet::PartViewPtr view;
  };
  struct Halved {
    SolidPtr from;
    doc::Numbers plane;            // its directions and depth
    std::optional<SolidPtr> half;  // null: nothing is left; nullopt: it can't be cut
  };
  using ModelPtr = std::shared_ptr<const Model>;
  ModelPtr modelOf(const SolidPtr& solid, Progress* progress);
  // The solids as the view has them; `message` says which couldn't be cut.
  std::vector<ViewBody> shown(const std::vector<ViewBody>& bodies, const doc::Axes& axes, std::optional<double> cut,
                              Progress* progress, std::string* message);
  std::deque<ModelPtr> models_;
  std::deque<Drawn> views_;
  std::deque<Halved> halves_;
  size_t drawn_ = 0;
};

}  // namespace aiocad::part
