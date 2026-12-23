// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>

#include "document/document.h"
#include "part/build.h"
#include "part_test_util.h"

namespace aiocad::part {

// The enclosure of acceptance test 2, as the app would make it.
struct Enclosure {
  std::shared_ptr<doc::Document> d = std::make_shared<doc::Document>();
  Builder builder;
  EntityId wall, body, base, sides[4], block, round, shell, bosses, circles[4], pads, fanSketch, fan;

  EntityId extrude(EntityId sketch, const char* result, double length) {
    const EntityId id = d->create("extrude");
    d->set(id, "sketch", doc::Ref{sketch});
    d->set(id, "body", doc::Ref{body});
    d->set(id, "result", std::string(result));
    d->set(id, "length", length);
    return id;
  }
  EntityId circle(EntityId sketch, double x, double y, double r) {
    const EntityId id = d->create("circle");
    d->set(id, "owner", doc::Ref{sketch});
    d->set(id, "centre", doc::Point{x, y});
    d->set(id, "radius", r);
    return id;
  }
  // The shape at a point of the body as it is now.
  doc::ShapeRef at(TopAbs_ShapeEnum kind, gp_Pnt p) {
    const Solid& s = *now()->bodies.at(body);
    return s.refer(through(s, kind, {p}).at(0), body);
  }
  // Builds what is pending too.
  PartPtr now() {
    std::vector<doc::Entity> all;
    for (EntityId id = 1; id < d->nextId(); ++id) {
      if (const auto e = d->getPending(id)) all.push_back(*e);
    }
    return builder.build(all);
  }
  Enclosure() {
    d->begin("enclosure");
    wall = d->create("variable", "wall");
    d->set(wall, "expression", std::string("2 mm"));
    body = d->create("body");
    base = d->create("sketch");
    const doc::Point p[] = {{0, 0}, {120, 0}, {120, 80}, {0, 80}};
    for (int i = 0; i < 4; ++i) {
      sides[i] = d->create("line");
      d->set(sides[i], "owner", doc::Ref{base});
      d->set(sides[i], "start", p[i]);
      d->set(sides[i], "end", p[(i + 1) % 4]);
    }
    block = extrude(base, "new", 40);
    const doc::Shapes corners{at(TopAbs_EDGE, {0, 0, 5}), at(TopAbs_EDGE, {120, 0, 5}), at(TopAbs_EDGE, {120, 80, 5}),
                              at(TopAbs_EDGE, {0, 80, 5})};
    round = d->create("fillet");
    d->set(round, "body", doc::Ref{body});
    d->set(round, "edges", corners);
    d->set(round, "radius", 6.0);
    const auto top = at(TopAbs_FACE, {60, 40, 40});
    shell = d->create("shell");
    d->set(shell, "body", doc::Ref{body});
    d->set(shell, "faces", doc::Shapes{top});
    d->setExpression(shell, "thickness", "wall");
    d->commit();
    d->begin("bosses");
    const auto floor = at(TopAbs_FACE, {60, 40, 2});
    bosses = d->create("sketch");
    d->set(bosses, "plane", std::string("face"));
    d->set(bosses, "face", doc::Shapes{floor});
    const doc::Point c[] = {{12, 12}, {108, 12}, {108, 68}, {12, 68}};
    for (int i = 0; i < 4; ++i) circles[i] = circle(bosses, c[i].x, c[i].y, 4);
    pads = extrude(bosses, "add", 10);
    fanSketch = d->create("sketch");
    circle(fanSketch, 60, 40, 15);
    fan = extrude(fanSketch, "cut", 1);
    d->set(fan, "extent", std::string("through"));
    d->commit();
  }
  double volume(const PartPtr& p) const { return volumeOf(p->bodies.at(body)->shape()); }
  static double expected(double t) {
    const double q = std::max(0.0, 6 - t), k = 4 - geom2d::kPi;
    return (9600 - k * 36) * 40 - ((120 - 2 * t) * (80 - 2 * t) - k * q * q) * (40 - t) + 4 * geom2d::kPi * 16 * 10 - geom2d::kPi * 225 * t;
  }
  void change(EntityId id, const char* prop, doc::Value v) {
    d->begin("change");
    d->set(id, prop, std::move(v));
    d->commit();
  }
  static void allBuilt(const PartPtr& p) {
    for (const auto& s : p->steps) EXPECT_EQ(s.status, StepState::Built) << s.type << " " << s.id << ": " << s.message;
  }
};

}  // namespace aiocad::part
