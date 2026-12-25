// SPDX-License-Identifier: GPL-3.0-or-later
// Copies of solids, for patterns and mirror images.
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_Transform.hxx>

#include <gp.hxx>

#include <numbers>

#include "part/operate.h"

namespace aiocad::part {

using namespace ops;

Solid copies(const Solid& of, const std::vector<Copy>& to, EntityId id, Progress* progress) {
  const std::string step = std::to_string(id);
  TopoDS_Compound all;
  BRep_Builder b;
  b.MakeCompound(all);
  NamedFaces names;
  for (const Copy& c : to) {
    checkCancel(progress);
    // With geometry of its own: OCCT's operations edit edges where they are.
    BRepBuilderAPI_Transform op(of.shape(), c.by, true, false);
    if (!op.IsDone()) bad("it can't be copied");
    const auto solids = subShapes(op.Shape(), TopAbs_SOLID);
    for (int i = 1; i <= solids.Extent(); ++i) b.Add(all, solids(i));
    for (int i = 1; i <= of.faces().Extent(); ++i) {
      const TopoDS_Shape& f = of.faces()(i);
      names.push_back({op.ModifiedShape(f), {shorten(step + "<" + of.name(f) + c.mark + ">", kMaxFaceName)}});
    }
  }
  return Solid(tidy(all), names, step);
}

Solid combineAll(const Solid& body, const Solid& tools, Result result, EntityId id, Progress* progress) {
  const std::string step = std::to_string(id);
  const char* failure = result == Result::Cut ? "nothing would be left of the body" : "the solids can't be combined";
  return made(failure, {&body, &tools}, [&] {
    Solid s = result == Result::Cut ? boolean<BRepAlgoAPI_Cut>(body, tools, step, progress)
                                    : boolean<BRepAlgoAPI_Fuse>(body, tools, step, progress);
    if (subShapes(s.shape(), TopAbs_SOLID).IsEmpty()) return s;
    s.learnVolume(body);
    const double before = body.volume();
    if (std::abs(before - s.volume()) <= 1e-9 * before) {
      bad(result == Result::Cut ? "there is nothing to cut: no copy reaches the body" : "every copy lies inside the body");
    }
    return s;
  });
}

Solid imported(const TopoDS_Shape& solid, EntityId id) {
  const std::string step = std::to_string(id);
  NamedFaces names;
  const auto faces = subShapes(solid, TopAbs_FACE);
  for (int i = 1; i <= faces.Extent(); ++i) names.push_back({faces(i), {step + "/f" + std::to_string(i)}});
  return Solid(solid, names, step);
}

gp_Trsf Placement::transform() const {
  gp_Trsf all, next;
  all.SetScaleFactor(scale);
  const gp_Dir axes[] = {gp::DX(), gp::DY(), gp::DZ()};
  const double turns[] = {rx, ry, rz};
  for (int k = 0; k < 3; ++k) {
    next.SetRotation(gp_Ax1(gp::Origin(), axes[k]), turns[k] * std::numbers::pi / 180);
    all.PreMultiply(next);
  }
  next.SetTranslation(gp_Vec(x, y, z));
  all.PreMultiply(next);
  return all;
}

Solid placed(const Solid& of, const Placement& by, EntityId id) {
  return made("it can't be put there", {}, [&] {
    BRepBuilderAPI_Transform op(of.shape(), by.transform(), true, false);  // with geometry of its own
    if (!op.IsDone()) bad("it can't be put there");
    const auto solids = subShapes(op.Shape(), TopAbs_SOLID);
    NamedFaces names;
    for (int i = 1; i <= of.faces().Extent(); ++i) names.push_back({op.ModifiedShape(of.faces()(i)), of.namesOf(of.faces()(i))});
    return Solid(solids.Extent() == 1 ? solids(1) : op.Shape(), names, std::to_string(id));
  });
}

}  // namespace aiocad::part
