// SPDX-License-Identifier: GPL-3.0-or-later
#include "document/floors.h"

#include <algorithm>
#include <vector>

#include "document/building.h"
#include "document/edit.h"
#include "document/schema.h"
#include "document/transact.h"
#include "error.h"

namespace aiocad::doc {

namespace {

size_t indexOf(const std::vector<Storey>& all, EntityId id) {
  for (size_t i = 0; i < all.size(); ++i) {
    if (all[i].id == id) return i;
  }
  throw Error(ErrorKind::NotFound, "no floor #" + std::to_string(id));
}

// Their order from the lowest, the ground floor staying 0.
void number(Document& d, const std::vector<Storey>& all) {
  const auto ground = int64_t(indexOf(all, kNoEntity));
  for (size_t i = 0; i < all.size(); ++i) {
    const int64_t order = int64_t(i) - ground;
    if (all[i].id && all[i].order != order) d.set(all[i].id, "order", order);
  }
}

}  // namespace

EntityId addFloor(Document& d, const std::string& name, EntityId beside, bool above) {
  return inTransaction(d, "Add floor", [&] {
    std::vector<Storey> all = pendingStoreysOf(d);
    const size_t at = indexOf(all, beside);
    Storey s = all[at];
    s.id = d.create("level", name);
    s.order = 0;  // of none: it gets its own
    d.set(s.id, "height", s.height);
    d.set(s.id, "slab_thickness", s.slab);
    all.insert(all.begin() + ptrdiff_t(above ? at + 1 : at), s);
    number(d, all);
    return s.id;
  });
}

EntityId copyFloor(Document& d, EntityId source, const std::string& name, const FloorCopy& with) {
  return inTransaction(d, "Copy floor", [&] {
    std::vector<EntityId> ids, roofs;
    for (EntityId id : d.listPending()) {
      const auto e = d.getPending(id);
      const auto owner = e->props.find("owner");
      if (owner == e->props.end() || std::get<Ref>(owner->second).id != source) continue;
      const std::string& t = e->type;
      if (t == "roof") {
        roofs.push_back(id);
      } else if (t == "wall" || t == "column" || t == "beam" || t == "slab" || (t == "room" && with.rooms) ||
                 (t == "stair" && with.stairs) || (with.drawing && t != "image" && findType(t)->drawable2d)) {
        ids.push_back(id);
      }
    }
    const EntityId level = addFloor(d, name, source, true);
    if (!ids.empty()) {
      const std::vector<EntityId> copies = aiocad::doc::edit::transform(d, ids, geom2d::Affine{}, true, "Copy floor");
      for (size_t i = 0; i < copies.size(); ++i) {
        d.set(copies[i], "owner", Ref{level});
        if (i < ids.size()) {  // then come the walls' openings
          if (const std::string was = d.getPending(ids[i])->name; !was.empty()) d.rename(copies[i], was);
        }
      }
    }
    if (with.roofs) {
      for (EntityId id : roofs) d.set(id, "owner", Ref{level});
    }
    return level;
  });
}

void moveFloor(Document& d, EntityId level, int steps) {
  inTransaction(d, "Move floor", [&] {
    std::vector<Storey> all = pendingStoreysOf(d);
    if (level == kNoEntity) throw Error(ErrorKind::InvalidArgument, "the ground floor stays where it is");
    const auto from = ptrdiff_t(indexOf(all, level));
    const ptrdiff_t to = std::clamp<ptrdiff_t>(from + steps, 0, ptrdiff_t(all.size()) - 1);
    const Storey s = all[size_t(from)];
    all.erase(all.begin() + from);
    all.insert(all.begin() + to, s);
    number(d, all);
    return 0;
  });
}

}  // namespace aiocad::doc
