// SPDX-License-Identifier: GPL-3.0-or-later
#include "plan/furniture.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace aiocad::plan {
namespace {

constexpr Surface kWood = Surface::Furniture, kSoft = Surface::Fabric, kWhite = Surface::Ceramic, kSteel = Surface::Metal;

// An item in its library frame: x from -width/2 to width/2, y from its back (0) to `depth`.
struct Model {
  double width, depth, height;
  std::vector<Solid> solids;

  Model& box(Surface s, double x0, double y0, double z0, double x1, double y1, double z1) {
    solids.push_back({{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, {}, z0, z1, s});
    return *this;
  }
  // An ellipse with half axes rx and ry; in steps small enough to have no edges drawn between them.
  static Ring oval(double cx, double cy, double rx, double ry, int n = 40) {
    Ring r;
    for (int i = 0; i < n; ++i) {
      const double a = 2 * geom2d::kPi * i / n;
      r.push_back({cx + rx * std::cos(a), cy + ry * std::sin(a)});
    }
    return r;
  }
  Model& cylinder(Surface s, double cx, double cy, double r, double z0, double z1) {
    solids.push_back({oval(cx, cy, r, r), {}, z0, z1, s});
    return *this;
  }
  // A rim around an opening, and what is at its bottom.
  Model& bowl(Surface s, Ring outer, Ring inner, double z0, double bottom, double z1) {
    solids.push_back({outer, {}, z0, bottom, s});
    std::reverse(inner.begin(), inner.end());
    solids.push_back({std::move(outer), std::move(inner), bottom, z1, s});
    return *this;
  }
  // Four legs inside a rectangle.
  Model& legs(Surface s, double x0, double y0, double x1, double y1, double t, double z1) {
    box(s, x0, y0, 0, x0 + t, y0 + t, z1).box(s, x1 - t, y0, 0, x1, y0 + t, z1);
    return box(s, x0, y1 - t, 0, x0 + t, y1, z1).box(s, x1 - t, y1 - t, 0, x1, y1, z1);
  }
  // A chair on [x0, x1] × [y0, y1] with its back at y1, or at y0.
  Model& chair(double x0, double y0, double x1, double y1, bool backAtEnd) {
    legs(kWood, x0 + 20, y0 + 20, x1 - 20, y1 - 20, 40, 420);
    box(kSoft, x0 + 10, y0 + 10, 420, x1 - 10, y1 - 10, 470);
    return backAtEnd ? box(kWood, x0 + 20, y1 - 50, 470, x1 - 20, y1 - 20, 880) : box(kWood, x0 + 20, y0 + 20, 470, x1 - 20, y0 + 50, 880);
  }
};

Ring rect(double x0, double y0, double x1, double y1) { return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}; }

Model bed(double w, int pillows) {
  Model m{w, 2000, 500, {}};
  const double h = w / 2;
  m.box(kWood, -h, 0, 0, h, 80, 950).box(kWood, -h, 80, 80, h, 2000, 300);
  m.legs(kWood, -h + 40, 100, h - 40, 1980, 70, 80);
  m.box(kWhite, -h + 30, 90, 300, h - 30, 1980, 500);  // the mattress
  m.box(kSoft, -h + 15, 700, 300, h - 15, 1990, 520);  // the blanket over it
  const double each = (w - 140 - 60 * (pillows - 1)) / pillows;
  for (int i = 0; i < pillows; ++i) {
    const double x = -h + 70 + i * (each + 60);
    m.box(kSoft, x, 120, 500, x + each, 520, 600);
  }
  return m;
}

Model sofa(double w, int seats) {
  Model m{w, 900, 800, {}};
  const double h = w / 2;
  m.box(kSoft, -h, 0, 60, h, 200, 800).box(kSoft, -h, 200, 60, -h + 180, 900, 600).box(kSoft, h - 180, 200, 60, h, 900, 600);
  m.box(kSoft, -h + 180, 200, 60, h - 180, 880, 280);
  m.legs(kWood, -h + 30, 30, h - 30, 870, 60, 60);
  const double each = (w - 360 - 20 * (seats + 1)) / seats;
  for (int i = 0; i < seats; ++i) {
    const double x = -h + 180 + 20 + i * (each + 20);
    m.box(kSoft, x, 200, 280, x + each, 880, 430);
  }
  return m;
}

Model dining(double w, int pairs) {
  Model m{w, 1400, 750, {}};
  m.box(kWood, -w / 2, 300, 710, w / 2, 1100, 750).legs(kWood, -w / 2 + 40, 340, w / 2 - 40, 1060, 70, 710);
  for (int i = 0; i < pairs; ++i) {
    const double x = (i - (pairs - 1) / 2.0) * 600;
    m.chair(x - 225, 0, x + 225, 450, false).chair(x - 225, 950, x + 225, 1400, true);
  }
  return m;
}

struct Named {
  std::string_view id;
  Model model;
};

const std::vector<Named>& models() {
  static const std::vector<Named> all = [] {
    std::vector<Named> v;
    const auto add = [&](std::string_view id, Model m) { v.push_back({id, std::move(m)}); };
    add("bed_double", bed(1500, 2));
    add("bed_king", bed(1800, 2));
    add("bed_single", bed(900, 1));
    add("wardrobe", Model{1200, 600, 2100, {}}
                        .box(kWood, -600, 0, 0, 600, 575, 2100)
                        .box(kWood, -595, 575, 60, -3, 595, 2090)
                        .box(kWood, 3, 575, 60, 595, 595, 2090)
                        .box(kSteel, -40, 595, 950, -25, 600, 1150)
                        .box(kSteel, 25, 595, 950, 40, 600, 1150));
    add("bedside_table", Model{450, 400, 550, {}}
                             .box(kWood, -225, 0, 100, 225, 385, 530)
                             .box(kWood, -225, 0, 530, 225, 400, 550)
                             .legs(kWood, -215, 10, 215, 380, 40, 100)
                             .box(kWood, -210, 385, 330, 210, 395, 515)
                             .box(kWood, -210, 385, 115, 210, 395, 315)
                             .cylinder(kSteel, 0, 200, 60, 550, 565)
                             .cylinder(kSteel, 0, 200, 12, 565, 780)
                             .cylinder(kWhite, 0, 200, 110, 780, 960));
    add("desk", Model{1200, 1005, 750, {}}
                    .box(kWood, -600, 0, 715, 600, 600, 750)
                    .box(kWood, -600, 0, 0, -565, 600, 715)
                    .box(kWood, 565, 0, 0, 600, 600, 715)
                    .box(kWood, -565, 0, 350, 565, 25, 715)
                    .chair(-225, 555, 225, 1005, true));
    add("sofa_3", sofa(2100, 3));
    add("sofa_2", sofa(1500, 2));
    add("armchair", sofa(850, 1));
    add("coffee_table", Model{1100, 600, 400, {}}
                            .box(kWood, -550, 0, 360, 550, 600, 400)
                            .legs(kWood, -520, 30, 520, 570, 60, 360)
                            .box(kWood, -500, 50, 120, 500, 550, 140));
    add("tv_unit", Model{1800, 450, 500, {}}
                       .box(kWood, -900, 0, 60, 900, 430, 500)
                       .box(kWood, -895, 430, 70, -303, 450, 490)
                       .box(kWood, -297, 430, 70, 297, 450, 490)
                       .box(kWood, 303, 430, 70, 895, 450, 490)
                       .box(kSteel, -150, 60, 500, 150, 180, 520)
                       .box(kSteel, -600, 70, 560, 600, 110, 1240)
                       .box(kSteel, -40, 90, 520, 40, 110, 560));
    add("dining_4", dining(1200, 2));
    add("dining_6", dining(1800, 3));
    {
      Model m{2400, 600, 900, {}};
      m.box(kSteel, -1200, 0, 0, 1200, 500, 100).box(kWood, -1200, 0, 100, 1200, 550, 860).box(kWhite, -1200, 0, 860, 1200, 600, 900);
      for (int i = 0; i < 4; ++i) m.box(kWood, -1197 + i * 600, 550, 110, -603 + i * 600, 570, 850);
      add("counter", std::move(m));
    }
    // A sink or a hob on a counter is hidden in it up to the worktop; alone it is its own cabinet.
    add("kitchen_sink", Model{800, 500, 900, {}}
                            .box(kWood, -400, 0, 0, 400, 500, 900)
                            .bowl(kSteel, rect(-400, 0, 400, 500), rect(-340, 80, 340, 460), 900, 903, 915)
                            .cylinder(kSteel, 0, 40, 25, 915, 1150)
                            .box(kSteel, -12, 40, 1126, 12, 230, 1150));
    {
      Model m{600, 520, 900, {}};
      m.box(kWood, -300, 0, 0, 300, 520, 900).box(kSteel, -300, 0, 900, 300, 520, 908);
      for (const auto& [x, y, r] : {std::array{-140.0, 140.0, 90.0}, {140.0, 140.0, 70.0}, {-140.0, 380.0, 70.0}, {140.0, 380.0, 90.0}}) {
        m.cylinder(kSteel, x, y, r, 908, 930);
      }
      add("hob", std::move(m));
    }
    add("fridge", Model{700, 700, 1800, {}}
                      .box(kWhite, -350, 0, 0, 350, 620, 1800)
                      .box(kWhite, -347, 625, 30, 347, 680, 1150)
                      .box(kWhite, -347, 625, 1160, 347, 680, 1795)
                      .box(kSteel, -320, 680, 700, -295, 700, 1100)
                      .box(kSteel, -320, 680, 1210, -295, 700, 1500));
    add("wc", Model{400, 700, 400, {}}
                  .box(kWhite, -200, 0, 380, 200, 180, 780)
                  .box(kWhite, -110, 0, 0, 110, 480, 250)
                  .bowl(kWhite, Model::oval(0, 450, 180, 250), Model::oval(0, 460, 125, 185), 230, 260, 400));
    add("basin", Model{550, 450, 850, {}}
                     .cylinder(kWhite, 0, 190, 90, 0, 700)
                     .bowl(kWhite, rect(-275, 0, 275, 450), Model::oval(0, 240, 200, 150), 690, 710, 850)
                     .cylinder(kSteel, 0, 60, 20, 850, 980)
                     .box(kSteel, -10, 60, 960, 10, 170, 980));
    add("shower", Model{900, 900, 50, {}}
                      .bowl(kWhite, rect(-450, 0, 450, 900), rect(-400, 50, 400, 850), 0, 20, 50)
                      .cylinder(kSteel, 0, 450, 50, 20, 24)
                      .box(kSteel, -12, 0, 900, 12, 24, 2100)
                      .box(kSteel, -12, 24, 2080, 12, 300, 2100)
                      .cylinder(kSteel, 0, 300, 110, 2065, 2080));
    add("bathtub", Model{1700, 750, 550, {}}
                       .bowl(kWhite, rect(-850, 0, 850, 750), rect(-780, 70, 780, 680), 0, 130, 550)
                       .cylinder(kSteel, -815, 375, 18, 550, 700)
                       .box(kSteel, -815, 365, 680, -690, 385, 700));
    return v;
  }();
  return all;
}

}  // namespace

std::vector<std::string_view> furnitureModels() {
  std::vector<std::string_view> ids;
  for (const Named& n : models()) ids.push_back(n.id);
  return ids;
}

std::vector<Solid> furnitureSolids(std::string_view source, const geom2d::Box2& box, double height) {
  constexpr std::string_view kPrefix = "library:";
  if (source.substr(0, kPrefix.size()) != kPrefix) return {};
  source.remove_prefix(kPrefix.size());
  for (const Named& n : models()) {
    if (n.id != source) continue;
    const Model& m = n.model;
    const double sx = (box.max.x - box.min.x) / m.width, sy = (box.max.y - box.min.y) / m.depth, sz = height / m.height;
    std::vector<Solid> out = m.solids;
    for (Solid& s : out) {
      for (Ring* r : {&s.ring, &s.hole}) {
        for (Vec2& p : *r) p = {box.min.x + (p.x + m.width / 2) * sx, box.min.y + p.y * sy};
      }
      s.bottom *= sz;
      s.top *= sz;
    }
    return out;
  }
  return {};
}

}  // namespace aiocad::plan
