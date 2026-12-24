// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/box.h"

#include <algorithm>

#include "error.h"

namespace aiocad::doc {

std::vector<Entity> boxParts(EntityId body, EntityId first, const BoxShape& b,
                             const std::map<std::string, std::string, std::less<>>& exprs) {
  std::vector<Entity> out;
  const auto add = [&](const char* type, decltype(Entity::props) props) -> Entity& {
    out.push_back({first + out.size(), type, "", std::move(props), {}});
    return out.back();
  };
  const auto bind = [&](Entity& e, const char* prop, const char* of) {
    if (const auto it = exprs.find(std::string_view(of)); it != exprs.end()) e.exprs[prop] = it->second;
  };
  Entity& s = add("sketch", {{"offset", b.z}, {"x", b.x}, {"y", b.y}, {"visible", false}});
  bind(s, "offset", "z");
  bind(s, "x", "x");
  bind(s, "y", "y");
  const EntityId sketch = s.id;
  const EntityId outline =
      add("polyline", {{"owner", Ref{sketch}},
                       {"vertices", Points{{0, 0, 0}, {b.width, 0, 0}, {b.width, b.depth, 0}, {0, b.depth, 0}}},
                       {"closed", true}}).id;
  add("constraint", {{"kind", std::string("coincident")}, {"anchors", Anchors{{outline, "v0"}, {sketch, "origin"}}}});
  for (int i = 0; i < 4; ++i) {
    add("constraint", {{"kind", std::string(i % 2 ? "vertical" : "horizontal")},
                       {"anchors", Anchors{{outline, "s" + std::to_string(i)}}}});
  }
  const double gap = std::max(b.width, b.depth) * 0.12;
  Entity& w = add("dimension", {{"owner", Ref{sketch}}, {"kind", std::string("linear")},
                                {"points", Points{{0, 0, 0}, {b.width, 0, 0}, {b.width / 2, -gap, 0}}},
                                {"anchors", Anchors{{outline, "v0"}, {outline, "v1"}}},
                                {"driving", true}, {"length", b.width}});
  bind(w, "length", "width");
  Entity& d = add("dimension", {{"owner", Ref{sketch}}, {"kind", std::string("linear")}, {"rotation", 90.0},
                                {"points", Points{{0, 0, 0}, {0, b.depth, 0}, {-gap, b.depth / 2, 0}}},
                                {"anchors", Anchors{{outline, "v0"}, {outline, "v3"}}},
                                {"driving", true}, {"length", b.depth}});
  bind(d, "length", "depth");
  Entity& e = add("extrude", {{"sketch", Ref{sketch}}, {"body", Ref{body}}, {"length", b.height}});
  bind(e, "length", "height");
  return out;
}

EntityId addBox(Document& d, const BoxShape& box, const std::string& name, const std::string& label) {
  if (!(box.width > 0 && box.depth > 0 && box.height > 0)) {
    throw Error(ErrorKind::InvalidArgument, "a box's width, depth and height must be above 0");
  }
  const bool own = !d.inTransaction();
  if (own) d.begin(label);
  try {
    const EntityId body = d.create("body", name);
    for (Entity& e : boxParts(body, body + 1, box)) {
      const EntityId id = d.create(e.type);
      if (id != e.id) throw Error(ErrorKind::Internal, "box: ids aren't consecutive");
      for (auto& [prop, v] : e.props) d.set(id, prop, std::move(v));
    }
    if (own) d.commit();
    return body;
  } catch (...) {
    if (own && d.inTransaction()) d.abort();
    throw;
  }
}

}  // namespace aiocad::doc
