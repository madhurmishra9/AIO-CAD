// SPDX-License-Identifier: GPL-3.0-or-later
#include "geom/scene_file.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <set>
#include <utility>

#include <nlohmann/json.hpp>

#include "error.h"

namespace aiocad::geom {

namespace {

// What isn't a direction points up.
std::array<float, 3> unit(const float* n) {
  const double len = std::sqrt(double(n[0]) * n[0] + double(n[1]) * n[1] + double(n[2]) * n[2]);
  if (!(len > 1e-6) || !std::isfinite(len)) return {0, 0, 1};
  return {float(n[0] / len), float(n[1] / len), float(n[2] / len)};
}

double linear(uint32_t byte) {
  const double c = double(byte & 0xFF) / 255;
  return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

std::array<double, 3> turn(const std::array<double, 4>& q, const std::array<double, 3>& p) {
  const auto& [x, y, z, w] = q;
  const std::array<double, 3> t{2 * (y * p[2] - z * p[1]), 2 * (z * p[0] - x * p[2]), 2 * (x * p[1] - y * p[0])};
  return {p[0] + w * t[0] + y * t[2] - z * t[1], p[1] + w * t[1] + z * t[0] - x * t[2], p[2] + w * t[2] + x * t[1] - y * t[0]};
}

// OBJ ends a name at a blank.
std::string word(const std::string& name) {
  std::string out;
  for (const char c : name) out += static_cast<unsigned char>(c) <= 0x20 || c == 0x7F ? '_' : c;
  return out.empty() ? "object" : out;
}

}  // namespace

size_t SceneFile::triangles() const {
  size_t n = 0;
  for (const Object& o : objects) n += shapes[size_t(o.shape)].mesh->triangleCount();
  return n;
}

std::vector<uint8_t> toGlb(const SceneFile& scene, Progress* progress) {
  using nlohmann::json;
  std::vector<uint8_t> bin;
  json views = json::array(), accessors = json::array(), meshes = json::array(), materials = json::array(), nodes = json::array();
  const auto put = [&](uint32_t v) {
    for (int shift : {0, 8, 16, 24}) bin.push_back(uint8_t(v >> shift));
  };
  std::map<std::pair<uint32_t, bool>, size_t> looks;
  const auto look = [&](uint32_t rgba, bool open) {
    const auto [it, fresh] = looks.emplace(std::pair{rgba, open}, materials.size());
    if (fresh) {
      char name[16];
      std::snprintf(name, sizeof name, "#%08X", unsigned(rgba));
      json m{{"name", name},
             {"pbrMetallicRoughness",
              {{"baseColorFactor", {linear(rgba >> 24), linear(rgba >> 16), linear(rgba >> 8), double(rgba & 0xFF) / 255}},
               {"metallicFactor", 0.0},
               {"roughnessFactor", 0.6}}}};
      if ((rgba & 0xFF) != 0xFF) m["alphaMode"] = "BLEND";
      if (open) m["doubleSided"] = true;
      materials.push_back(std::move(m));
    }
    return it->second;
  };
  // Each mesh once in the file, also if it is shown in several colours.
  std::map<const Mesh*, json> written;
  std::vector<int> meshOf;  // of each shape; -1: it has no triangles
  for (const SceneFile::Shape& s : scene.shapes) {
    checkCancel(progress);
    const Mesh& m = *s.mesh;
    if (m.indices.empty()) {
      meshOf.push_back(-1);
      continue;
    }
    json& primitive = written[&m];
    if (primitive.is_null()) {
      const size_t points = m.positions.size() / 3;
      const size_t need = bin.size() + m.positions.size() * 8 + m.indices.size() * 4;
      if (need > size_t(std::numeric_limits<int32_t>::max())) throw Error(ErrorKind::Geometry, "too large for a glTF file: export fewer objects");
      bin.reserve(need);
      std::array<float, 3> lo, hi;
      lo.fill(std::numeric_limits<float>::max()), hi.fill(std::numeric_limits<float>::lowest());
      const auto view = [&](size_t from, int target) {
        views.push_back({{"buffer", 0}, {"byteOffset", from}, {"byteLength", bin.size() - from}, {"target", target}});
        return views.size() - 1;
      };
      size_t from = bin.size();
      for (size_t i = 0; i < m.positions.size(); ++i) {
        const float v = float(double(m.positions[i]) / 1000);
        if (!std::isfinite(v)) throw Error(ErrorKind::Geometry, "a mesh has a point that isn't a number");
        lo[i % 3] = std::min(lo[i % 3], v), hi[i % 3] = std::max(hi[i % 3], v);
        put(std::bit_cast<uint32_t>(v));
      }
      accessors.push_back({{"bufferView", view(from, 34962)}, {"componentType", 5126}, {"count", points}, {"type", "VEC3"}, {"min", lo}, {"max", hi}});
      primitive["attributes"]["POSITION"] = accessors.size() - 1;
      if (m.normals.size() == m.positions.size()) {
        from = bin.size();
        for (size_t i = 0; i < points; ++i) {
          for (const float v : unit(&m.normals[i * 3])) put(std::bit_cast<uint32_t>(v));
        }
        accessors.push_back({{"bufferView", view(from, 34962)}, {"componentType", 5126}, {"count", points}, {"type", "VEC3"}});
        primitive["attributes"]["NORMAL"] = accessors.size() - 1;
      }
      from = bin.size();
      for (const uint32_t i : m.indices) put(i);
      accessors.push_back({{"bufferView", view(from, 34963)}, {"componentType", 5125}, {"count", m.indices.size()}, {"type", "SCALAR"}});
      primitive["indices"] = accessors.size() - 1;
    }
    json here = primitive;
    here["material"] = look(s.rgba, s.open);
    meshes.push_back({{"primitives", json::array({std::move(here)})}});
    meshOf.push_back(int(meshes.size() - 1));
  }
  // The root turns z up into y up.
  json root{{"name", scene.title.empty() ? "AIO-CAD" : scene.title}, {"rotation", {-std::sqrt(0.5), 0.0, 0.0, std::sqrt(0.5)}}, {"children", json::array()}};
  nodes.push_back(json());
  std::vector<json> children(scene.groups.size(), json::array());
  for (const SceneFile::Object& o : scene.objects) {
    const int mesh = meshOf[size_t(o.shape)];
    if (mesh < 0) continue;
    json n{{"name", o.name}, {"mesh", mesh}};
    if (o.at != std::array<double, 3>{}) n["translation"] = {o.at[0] / 1000, o.at[1] / 1000, o.at[2] / 1000};
    if (o.turn != std::array<double, 4>{0, 0, 0, 1}) n["rotation"] = o.turn;
    (o.group < 0 ? root["children"] : children[size_t(o.group)]).push_back(nodes.size());
    nodes.push_back(std::move(n));
  }
  for (size_t g = 0; g < children.size(); ++g) {
    if (children[g].empty()) continue;
    root["children"].push_back(nodes.size());
    nodes.push_back({{"name", scene.groups[g]}, {"children", std::move(children[g])}});
  }
  if (root["children"].empty()) throw Error(ErrorKind::State, "there is nothing to export that shows");
  nodes[0] = std::move(root);
  const json all{{"asset", {{"version", "2.0"}, {"generator", "AIO-CAD"}}},
                 {"scene", 0},
                 {"scenes", {{{"nodes", {0}}}}},
                 {"nodes", std::move(nodes)},
                 {"meshes", std::move(meshes)},
                 {"materials", std::move(materials)},
                 {"accessors", std::move(accessors)},
                 {"bufferViews", std::move(views)},
                 {"buffers", {{{"byteLength", bin.size()}}}}};
  checkCancel(progress);
  // Names may hold anything: what isn't UTF-8 is replaced.
  std::string text = all.dump(-1, ' ', false, json::error_handler_t::replace);
  text.resize((text.size() + 3) / 4 * 4, ' ');
  std::vector<uint8_t> out;
  out.reserve(28 + text.size() + bin.size());
  std::swap(out, bin);  // `put` writes to `bin`
  put(0x46546C67), put(2), put(uint32_t(28 + text.size() + out.size()));
  put(uint32_t(text.size())), put(0x4E4F534A);
  bin.insert(bin.end(), text.begin(), text.end());
  put(uint32_t(out.size())), put(0x004E4942);
  bin.insert(bin.end(), out.begin(), out.end());
  return bin;
}

ObjFiles toObj(const SceneFile& scene, const std::string& mtlName, Progress* progress) {
  ObjFiles out;
  out.obj = "# AIO-CAD, units: mm, z up\nmtllib " + mtlName + "\n";
  out.mtl = "# AIO-CAD\n";
  std::set<uint32_t> looks;
  std::map<std::string, int> names;  // several objects may have one name
  char buf[160];
  size_t before = 0, normalsBefore = 0;
  for (const SceneFile::Object& o : scene.objects) {
    checkCancel(progress);
    const SceneFile::Shape& s = scene.shapes[size_t(o.shape)];
    const Mesh& m = *s.mesh;
    if (m.indices.empty()) continue;
    std::snprintf(buf, sizeof buf, "colour_%08X", unsigned(s.rgba));
    const std::string look = buf;
    if (looks.insert(s.rgba).second) {
      const auto part = [&](int shift) { return double((s.rgba >> shift) & 0xFF) / 255; };
      std::snprintf(buf, sizeof buf, "newmtl %s\nKd %.4f %.4f %.4f\nKs 0.1 0.1 0.1\nNs 50\nd %.4f\nillum 2\n", look.c_str(), part(24), part(16), part(8), part(0));
      out.mtl += buf;
    }
    std::string name = word(o.group < 0 ? o.name : scene.groups[size_t(o.group)] + "/" + o.name);
    if (const int n = names[name]++) name += "." + std::to_string(n);
    out.obj += "o " + name + "\nusemtl " + look + "\n";
    const size_t points = m.positions.size() / 3;
    const bool normals = m.normals.size() == m.positions.size();
    for (size_t i = 0; i < points; ++i) {
      const float* p = &m.positions[i * 3];
      std::array<double, 3> v = turn(o.turn, {p[0], p[1], p[2]});
      for (size_t k = 0; k < 3; ++k) v[k] += o.at[k];
      if (!std::isfinite(v[0] + v[1] + v[2])) throw Error(ErrorKind::Geometry, "a mesh has a point that isn't a number");
      std::snprintf(buf, sizeof buf, "v %.8g %.8g %.8g\n", v[0], v[1], v[2]);
      out.obj += buf;
    }
    if (normals) {
      for (size_t i = 0; i < points; ++i) {
        const std::array<float, 3> n = unit(&m.normals[i * 3]);
        const std::array<double, 3> v = turn(o.turn, {n[0], n[1], n[2]});
        std::snprintf(buf, sizeof buf, "vn %.5g %.5g %.5g\n", v[0], v[1], v[2]);
        out.obj += buf;
      }
    }
    for (size_t t = 0; t < m.triangleCount(); ++t) {
      if (t % 100000 == 0) checkCancel(progress);
      out.obj += 'f';
      for (size_t k = 0; k < 3; ++k) {
        const size_t i = m.indices[t * 3 + k] + size_t(1);
        out.obj += ' ' + std::to_string(before + i);
        if (normals) out.obj += "//" + std::to_string(normalsBefore + i);
      }
      out.obj += '\n';
    }
    before += points;
    if (normals) normalsBefore += points;
    if (out.obj.size() > size_t(1) << 31) throw Error(ErrorKind::Geometry, "too large for an OBJ file: export fewer objects");
  }
  if (before == 0) throw Error(ErrorKind::State, "there is nothing to export that shows");
  return out;
}

}  // namespace aiocad::geom
