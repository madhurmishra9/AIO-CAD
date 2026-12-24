// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/import.h"

#include <algorithm>
#include <cmath>
#include <map>

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>
#include <nlohmann/json.hpp>

#include "error.h"
#include "geom/exchange.h"
#include "geom/mesh_file.h"
#include "part/features.h"
#include "part/solid.h"

namespace aiocad::part {

using doc::EntityId;

namespace {

ModelPart partOf(const geom::SolidIn& s) {
  ModelPart p{s.name, s.rgba, s.solid.IsNull(), {}, {}, 0, 0};
  if (p.damaged) return p;
  try {
    p.faces = size_t(subShapes(s.solid, TopAbs_FACE).Extent());
    Bnd_Box box;
    if (p.faces <= 500) BRepBndLib::AddOptimal(s.solid, box, Standard_False, Standard_False);
    else BRepBndLib::Add(s.solid, box, Standard_False);
    box.SetGap(0);
    box.Get(p.low[0], p.low[1], p.low[2], p.high[0], p.high[1], p.high[2]);
    p.volume = volumeOf(s.solid);
  } catch (const Standard_Failure&) {
    p.damaged = true;
  }
  return p;
}

}  // namespace

Model readModel(std::string bytes, const std::string& format, const std::string& name, Progress* progress) {
  Model m;
  m.format = format, m.name = name;
  m.file = media::keepFile(std::move(bytes));
  if (format == "stl" || format == "obj") {
    m.mesh = true;
    const geom::Triangles t = format == "stl" ? geom::readStl(m.file->bytes, progress) : geom::readObj(m.file->bytes, progress);
    const geom::ShownMesh s = geom::toShow(t, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, progress);
    m.closed = s.closed;
    ModelPart p;
    for (size_t k = 0; k < 3; ++k) p.low[k] = s.mesh.boundsMin[k], p.high[k] = s.mesh.boundsMax[k];
    p.volume = s.volume;
    p.faces = t.corners.size();
    m.parts.push_back(std::move(p));
  } else if (format == "step" || format == "iges") {
    const geom::ExchangePtr in = geom::readExchange(*m.file, format == "iges", progress);
    m.loose = in->loose;
    for (const auto& s : in->solids) {
      checkCancel(progress);
      m.parts.push_back(partOf(s));
    }
  } else {
    throw Error(ErrorKind::InvalidArgument, "a file format that can't be imported");
  }
  return m;
}

std::string toJson(const Model& m) {
  nlohmann::json out{{"format", m.format}, {"mesh", m.mesh}, {"closed", m.closed}, {"loose", m.loose}, {"parts", nlohmann::json::array()}};
  for (const ModelPart& p : m.parts) {
    out["parts"].push_back({{"name", p.name},
                            {"colour", p.rgba},
                            {"damaged", p.damaged},
                            {"size", {p.high[0] - p.low[0], p.high[1] - p.low[1], p.high[2] - p.low[2]}},
                            {"volume", p.volume},
                            {"faces", p.faces}});
  }
  return out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::vector<EntityId> addModel(doc::Document& d, const Model& m, const ModelOptions& o, const std::string& label) {
  if (!(o.scale >= 1e-6 && o.scale <= 1e6)) throw Error(ErrorKind::InvalidArgument, "the scale is out of range");
  std::vector<size_t> which = o.parts;
  if (which.empty()) {
    for (size_t i = 0; i < m.parts.size(); ++i) {
      if (!m.parts[i].damaged) which.push_back(i);
    }
  }
  std::array<double, 3> low{HUGE_VAL, HUGE_VAL, HUGE_VAL}, high{-HUGE_VAL, -HUGE_VAL, -HUGE_VAL};
  for (const size_t i : which) {
    if (i >= m.parts.size() || m.parts[i].damaged) throw Error(ErrorKind::InvalidArgument, "that part can't be imported");
    for (size_t k = 0; k < 3; ++k) {
      low[k] = std::min(low[k], m.parts[i].low[k] * o.scale), high[k] = std::max(high[k], m.parts[i].high[k] * o.scale);
    }
  }
  if (which.empty()) throw Error(ErrorKind::InvalidArgument, "nothing is chosen to import");
  std::array<double, 3> move{};
  if (o.centre) move = {-(low[0] + high[0]) / 2, -(low[1] + high[1]) / 2, -low[2]};
  // Bodies of one name are numbered: "nut", "nut 2".
  std::map<std::string, size_t> names;
  for (const EntityId id : d.list("body")) {
    if (const auto e = d.get(id)) ++names[e->name];
  }
  const auto named = [&](const std::string& name) {
    std::string out = name;
    while (names[out] > 0) out = name + " " + std::to_string(++names[name]);
    ++names[out];
    return out;
  };
  const std::string media = d.addFile(m.file);
  const bool own = !d.inTransaction();
  if (own) d.begin(label);
  try {
    std::vector<EntityId> out;
    std::string file = m.name;
    if (file.size() > 255) file.erase(0, file.size() - 255);
    while (!file.empty() && (static_cast<unsigned char>(file[0]) & 0xC0) == 0x80) file.erase(0, 1);
    const std::string stem = file.substr(0, file.rfind('.') == 0 ? std::string::npos : file.rfind('.'));
    for (const size_t i : which) {
      const ModelPart& p = m.parts[i];
      const auto place = [&](EntityId id) {
        d.set(id, "media", media), d.set(id, "format", m.format), d.set(id, "file", file), d.set(id, "scale", o.scale);
        d.set(id, "x", move[0]), d.set(id, "y", move[1]), d.set(id, "z", move[2]);
      };
      const std::string name = !p.name.empty() ? p.name : m.parts.size() == 1 && !stem.empty() ? stem : o.unnamed + " " + std::to_string(i + 1);
      if (m.mesh) {
        const EntityId id = d.create("mesh", stem.empty() ? o.unnamed : stem);
        place(id);
        out.push_back(id);
        continue;
      }
      const EntityId body = d.create("body", named(name));
      if (p.rgba != 0) d.set(body, "colour", doc::Colour{p.rgba});
      const EntityId step = d.create("imported");
      d.set(step, "body", doc::Ref{body});
      d.set(step, "index", int64_t(i + 1));
      place(step);
      out.push_back(body);
    }
    if (own) d.commit();
    return out;
  } catch (...) {
    if (own && d.inTransaction()) d.abort();
    throw;
  }
}

}  // namespace aiocad::part
