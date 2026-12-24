// SPDX-License-Identifier: GPL-3.0-or-later
#include "part/export.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <unordered_map>

#include <APIHeaderSection_MakeHeader.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <DESTEP_Parameters.hxx>
#include <IGESCAFControl_Writer.hxx>
#include <IGESControl_Controller.hxx>
#include <IGESData_GlobalSection.hxx>
#include <IGESData_IGESModel.hxx>
#include <Interface_Static.hxx>
#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <STEPControl_Writer.hxx>
#include <Standard_Failure.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <XSControl_WorkSession.hxx>

#include "error.h"
#include "geom/exchange.h"
#include "geom/mesh.h"

namespace aiocad::part {

namespace {

template <class T>
T prop(const doc::Entity& e, const char* name, T otherwise) {
  const auto it = e.props.find(std::string_view(name));
  const T* v = it == e.props.end() ? nullptr : std::get_if<T>(&it->second);
  return v ? *v : otherwise;
}

using P3 = std::array<float, 3>;

// The corners of a mesh, each once: faces that meet have their own copies of the points between
// them, which may differ in the last digit.
class Corners {
 public:
  explicit Corners(double tolerance) : cell_(tolerance * 4), tol2_(tolerance * tolerance) {}
  uint32_t operator()(const float* p) {
    std::array<int64_t, 3> at{};
    for (int k = 0; k < 3; ++k) at[k] = int64_t(std::floor(p[k] / cell_));
    // A point near the side of its cell may have its twin next door.
    for (int64_t dx = -1; dx <= 1; ++dx) {
      for (int64_t dy = -1; dy <= 1; ++dy) {
        for (int64_t dz = -1; dz <= 1; ++dz) {
          const auto found = cells_.find(key(at[0] + dx, at[1] + dy, at[2] + dz));
          if (found == cells_.end()) continue;
          for (uint32_t i : found->second) {
            const double x = points[i][0] - p[0], y = points[i][1] - p[1], z = points[i][2] - p[2];
            if (x * x + y * y + z * z <= tol2_) return i;
          }
        }
      }
    }
    points.push_back({p[0], p[1], p[2]});
    cells_[key(at[0], at[1], at[2])].push_back(uint32_t(points.size() - 1));
    return uint32_t(points.size() - 1);
  }
  std::vector<P3> points;

 private:
  // Cells that share a key only cost a comparison.
  static uint64_t key(int64_t x, int64_t y, int64_t z) {
    return uint64_t(x) * 73856093u ^ uint64_t(y) * 19349663u ^ uint64_t(z) * 83492791u;
  }
  double cell_, tol2_;
  std::unordered_map<uint64_t, std::vector<uint32_t>> cells_;
};

void put32(std::vector<uint8_t>& out, uint32_t v) {
  for (int k = 0; k < 4; ++k) out.push_back(uint8_t(v >> (8 * k)));
}

// STEP's way to write other characters than ASCII (ISO 10303-21: UTF-16, or UTF-32 beyond that), which
// OCCT writes as they are.
std::string ascii(const std::string& utf8) {
  std::string out;
  out.reserve(utf8.size());
  for (size_t i = 0; i < utf8.size();) {
    const auto c = static_cast<unsigned char>(utf8[i]);
    if (c < 0x80) {
      out += utf8[i++];
      continue;
    }
    const size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
    uint32_t code = c & (0xFFu >> (n + 1));
    for (size_t k = 1; k < n && i + k < utf8.size(); ++k) code = code << 6 | (static_cast<unsigned char>(utf8[i + k]) & 0x3Fu);
    i += n;
    char hex[24];
    std::snprintf(hex, sizeof hex, code > 0xFFFF ? "\\X4\\%08X\\X0\\" : "\\X2\\%04X\\X0\\", unsigned(code));
    out += hex;
  }
  return out;
}

}  // namespace

std::vector<ExportBody> exportBodies(const std::vector<doc::Entity>& entities, const PartState& state,
                                     const std::vector<EntityId>& only) {
  std::map<EntityId, const doc::Entity*> layers;
  for (const auto& e : entities) {
    if (e.type == "layer") layers[e.id] = &e;
  }
  std::vector<ExportBody> out;
  for (const auto& e : entities) {
    const auto solid = state.bodies.find(e.id);
    const auto mesh = state.files.find(e.id);
    if (e.type == "body" ? solid == state.bodies.end() || !solid->second
                         : e.type != "mesh" || mesh == state.files.end() || !mesh->second->shown) {
      continue;
    }
    const auto on = layers.find(prop(e, "layer", doc::Ref{}).id);
    const doc::Entity* layer = on == layers.end() ? nullptr : on->second;
    if (only.empty() ? !prop(e, "visible", true) || (layer && !prop(*layer, "visible", true))
                     : std::find(only.begin(), only.end(), e.id) == only.end()) {
      continue;
    }
    uint32_t rgba = prop(e, "colour", doc::Colour{}).rgba;
    if (rgba == 0 && layer) rgba = prop(*layer, "colour", doc::Colour{}).rgba;
    out.push_back({e.id, e.name, rgba == 0 ? 0x808080FFu : rgba, e.type == "body" ? solid->second : nullptr,
                   e.type == "mesh" ? mesh->second : nullptr});
  }
  return out;
}

std::vector<ExportBody> exportAssembly(const std::vector<doc::Entity>& entities, const PartState& state, EntityId assembly) {
  const auto a = state.assemblies.find(assembly);
  if (a == state.assemblies.end()) throw Error(ErrorKind::NotFound, "that assembly isn't there");
  std::map<EntityId, const doc::Entity*> all;
  std::vector<EntityId> bodies;
  for (const auto& e : entities) all[e.id] = &e;
  for (const auto& [_, i] : a->second->instances) bodies.push_back(i.body);
  std::map<EntityId, ExportBody> shown;
  if (!bodies.empty()) {
    for (auto& b : exportBodies(entities, state, bodies)) shown[b.id] = std::move(b);
  }
  std::vector<ExportBody> out;
  for (const auto& [id, i] : a->second->instances) {
    const auto e = all.find(id);
    const auto body = shown.find(i.body);
    if (e == all.end() || body == shown.end() || !prop(*e->second, "visible", true)) continue;
    ExportBody b = body->second;
    b.body = b.id, b.bodyName = b.name, b.id = id, b.place = i.place;
    if (!e->second->name.empty()) b.name = e->second->name;
    if (const uint32_t own = prop(*e->second, "colour", doc::Colour{}).rgba) b.rgba = own;
    out.push_back(std::move(b));
  }
  return out;
}

std::vector<ExportBody> copies(std::vector<ExportBody> bodies) {
  std::map<EntityId, SolidPtr> made;  // of an assembly: each body once
  try {
    for (auto& b : bodies) {
      if (!b.solid) continue;
      SolidPtr& once = made[b.body ? b.body : b.id];
      if (once) {
        b.solid = once;
        continue;
      }
      b.solid = once = std::make_shared<Solid>(BRepBuilderAPI_Copy(b.solid->shape(), Standard_True, Standard_False).Shape(),
                                        NamedFaces{});
    }
  } catch (const Standard_Failure& e) {
    throw Error(ErrorKind::Geometry, std::string("OCCT: ") + e.GetMessageString());
  }
  return bodies;
}

StlResult toStl(const std::vector<ExportBody>& bodies, double deviation, double angle, Progress* progress) {
  if (!(deviation >= 1e-4 && deviation <= 10) || !(angle >= 0.01 && angle <= 1.6)) {
    throw Error(ErrorKind::InvalidArgument, "STL fineness out of range");
  }
  StlResult out;
  // Not "solid", with which text STL files begin.
  std::string header = "AIO-CAD binary STL, units: mm";
  header.resize(80, ' ');
  out.bytes.assign(header.begin(), header.end());
  put32(out.bytes, 0);
  for (const auto& b : bodies) {
    checkCancel(progress);
    geom::Mesh made;
    if (b.solid) made = geom::meshShape(placed(b.solid, b.place)->shape(), {deviation, angle}, progress);
    const geom::Mesh& m = b.solid ? made : b.mesh->shown->mesh;
    double size = 0;
    for (int k = 0; k < 3; ++k) size = std::max({size, std::abs(double(m.boundsMin[k])), std::abs(double(m.boundsMax[k]))});
    // A few steps of the numbers in the file.
    Corners corners(std::max(1e-6, size * 5e-7));
    std::vector<uint32_t> at(m.positions.size() / 3);
    for (size_t i = 0; i < at.size(); ++i) at[i] = corners(&m.positions[i * 3]);
    std::unordered_map<uint64_t, int> sides;  // from one corner to another: once each way
    for (size_t t = 0; t < m.triangleCount(); ++t) {
      const uint32_t v[3] = {at[m.indices[t * 3]], at[m.indices[t * 3 + 1]], at[m.indices[t * 3 + 2]]};
      if (v[0] == v[1] || v[1] == v[2] || v[2] == v[0]) continue;
      for (int k = 0; k < 3; ++k) {
        const uint32_t from = v[k], to = v[(k + 1) % 3];
        if (from < to) ++sides[uint64_t(from) << 32 | to];
        else --sides[uint64_t(to) << 32 | from];
      }
      const P3 &p = corners.points[v[0]], &q = corners.points[v[1]], &r = corners.points[v[2]];
      const double a[3] = {double(q[0]) - p[0], double(q[1]) - p[1], double(q[2]) - p[2]};
      const double c[3] = {double(r[0]) - p[0], double(r[1]) - p[1], double(r[2]) - p[2]};
      double n[3] = {a[1] * c[2] - a[2] * c[1], a[2] * c[0] - a[0] * c[2], a[0] * c[1] - a[1] * c[0]};
      const double len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
      for (double& x : n) x = len > 0 ? x / len : 0;
      for (double x : n) put32(out.bytes, std::bit_cast<uint32_t>(float(x)));
      for (const P3* x : {&p, &q, &r}) {
        for (float c3 : *x) put32(out.bytes, std::bit_cast<uint32_t>(c3));
      }
      out.bytes.push_back(0), out.bytes.push_back(0);
      ++out.triangles;
    }
    for (const auto& [_, n] : sides) out.closed = out.closed && n == 0;
  }
  if (out.triangles > UINT32_MAX) throw Error(ErrorKind::Geometry, "too many triangles for an STL file");
  for (int k = 0; k < 4; ++k) out.bytes[size_t(80 + k)] = uint8_t(uint32_t(out.triangles) >> (8 * k));
  return out;
}

void addTo(geom::SceneFile& scene, const std::vector<ExportBody>& bodies, double deviation, double angle, Progress* progress) {
  std::map<EntityId, std::shared_ptr<const geom::Mesh>> meshes;
  std::map<std::pair<const geom::Mesh*, uint32_t>, int> shapes;
  int group = -1;
  for (const ExportBody& b : bodies) {
    checkCancel(progress);
    auto& mesh = meshes[b.body ? b.body : b.id];
    if (!mesh) {
      mesh = b.solid ? std::make_shared<geom::Mesh>(geom::meshShape(b.solid->shape(), {deviation, angle}, progress))
                     : std::shared_ptr<const geom::Mesh>(b.mesh, &b.mesh->shown->mesh);
    }
    const auto [shape, fresh] = shapes.emplace(std::pair{mesh.get(), b.rgba}, int(scene.shapes.size()));
    if (fresh) scene.shapes.push_back({mesh, b.rgba, !b.solid && !b.mesh->closed});
    if (b.body && group < 0) group = int(scene.groups.size()), scene.groups.push_back(scene.title.empty() ? "Assembly" : scene.title);
    scene.objects.push_back({b.name, shape->second, b.body ? group : -1, {b.place.at[0], b.place.at[1], b.place.at[2]}, b.place.turn});
  }
}

std::string toIges(const std::vector<ExportBody>& bodies, Progress* progress) {
  std::lock_guard lock(geom::exchangeMutex());
  Message::DefaultMessenger()->ChangePrinters().Clear();  // it prints statistics
  // IGES files hold ASCII only.
  const auto plain = [](const std::string& utf8) {
    std::string out;
    for (const char c : utf8) {
      const auto u = static_cast<unsigned char>(c);
      if (u >= 0x20 && u < 0x7F) out += c;
      else if ((u & 0xC0) != 0x80) out += '_';  // once for each character
    }
    return out;
  };
  try {
    Handle(TDocStd_Document) d = new TDocStd_Document("BinXCAF");
    XCAFDoc_DocumentTool::SetLengthUnit(d, 0.001);
    const Handle(XCAFDoc_ShapeTool) shapes = XCAFDoc_DocumentTool::ShapeTool(d->Main());
    const Handle(XCAFDoc_ColorTool) colours = XCAFDoc_DocumentTool::ColorTool(d->Main());
    for (const auto& b : bodies) {
      if (!b.solid) continue;
      const TDF_Label at = shapes->AddShape(b.body ? placed(b.solid, b.place)->shape() : b.solid->shape(), Standard_False);
      TDataStd_Name::Set(at, TCollection_ExtendedString(plain(b.name).c_str()));
      const auto part = [&](int shift) { return double((b.rgba >> shift) & 0xFF) / 255; };
      colours->SetColor(at, Quantity_Color(part(24), part(16), part(8), Quantity_TOC_sRGB), XCAFDoc_ColorSurf);
    }
    checkCancel(progress);
    IGESControl_Controller::Init();  // its settings are there from here on
    Interface_Static::SetIVal("write.iges.brep.mode", 0);  // faces: what every program reads
    Handle(XSControl_WorkSession) session = new XSControl_WorkSession;
    session->SelectNorm("IGES");
    IGESCAFControl_Writer out(session, "MM");
    out.SetColorMode(Standard_True);
    out.SetNameMode(Standard_True);
    if (!out.Transfer(d)) throw Error(ErrorKind::Geometry, "the solids can't be written as IGES");
    checkCancel(progress);
    report(progress, 0.6);
    IGESData_GlobalSection head = out.Model()->GlobalSection();
    const auto text = [](const char* s) { return new TCollection_HAsciiString(s); };
    head.SetAuthorName(text("")), head.SetCompanyName(text("")), head.SetFileName(text("")), head.SetSystemId(text("AIO-CAD"));
    head.SetSendName(text("")), head.SetReceiveName(text(""));
    out.Model()->SetGlobalSection(head);
    std::ostringstream s;
    if (!out.Write(s)) throw Error(ErrorKind::Geometry, "writing IGES failed");
    report(progress, 0.95);
    return s.str();
  } catch (const Standard_Failure& e) {
    throw Error(ErrorKind::Geometry, std::string("OCCT IGES write: ") + e.GetMessageString());
  }
}

std::string toStep(const std::vector<ExportBody>& bodies, const std::string& title, Progress* progress) {
  // OCCT keeps STEP's settings and names in one place for the whole program.
  std::lock_guard lock(geom::exchangeMutex());
  Message::DefaultMessenger()->ChangePrinters().Clear();  // it prints statistics
  try {
    Handle(TDocStd_Document) d = new TDocStd_Document("BinXCAF");
    XCAFDoc_DocumentTool::SetLengthUnit(d, 0.001);  // the numbers are in mm
    const Handle(XCAFDoc_ShapeTool) shapes = XCAFDoc_DocumentTool::ShapeTool(d->Main());
    const Handle(XCAFDoc_ColorTool) colours = XCAFDoc_DocumentTool::ColorTool(d->Main());
    const auto call = [](const TDF_Label& at, const std::string& name) {
      TDataStd_Name::Set(at, TCollection_ExtendedString(name.c_str(), Standard_True));
    };
    const auto paint = [&](const TDF_Label& at, uint32_t rgba) {
      const auto part = [&](int shift) { return double((rgba >> shift) & 0xFF) / 255; };
      colours->SetColor(at, Quantity_Color(part(24), part(16), part(8), Quantity_TOC_sRGB), XCAFDoc_ColorSurf);
    };
    TDF_Label whole;  // of an assembly
    std::map<EntityId, std::pair<TDF_Label, uint32_t>> parts;
    for (const auto& b : bodies) {
      if (!b.solid) continue;
      if (!b.body) {
        const TDF_Label at = shapes->AddShape(b.solid->shape(), Standard_False);
        call(at, b.name), paint(at, b.rgba);
        continue;
      }
      if (whole.IsNull()) whole = shapes->NewShape(), call(whole, title);
      auto& [part, rgba] = parts[b.body];
      if (part.IsNull()) {
        part = shapes->AddShape(b.solid->shape(), Standard_False), rgba = b.rgba;
        call(part, b.bodyName), paint(part, b.rgba);
      }
      const TDF_Label at = shapes->AddComponent(whole, part, TopLoc_Location(transformOf(b.place)));
      call(at, b.name);
      if (b.rgba != rgba) paint(at, b.rgba);
    }
    if (!whole.IsNull()) shapes->UpdateAssemblies();
    checkCancel(progress);
    STEPCAFControl_Writer writer;
    writer.SetColorMode(Standard_True);
    writer.SetNameMode(Standard_True);
    DESTEP_Parameters params;
    params.WriteUnit = UnitsMethods_LengthUnit_Millimeter;
    if (!writer.Transfer(d, params, STEPControl_AsIs)) throw Error(ErrorKind::Geometry, "the solids can't be written as STEP");
    checkCancel(progress);
    report(progress, 0.6);
    APIHeaderSection_MakeHeader header(writer.ChangeWriter().Model());
    header.SetName(new TCollection_HAsciiString(title.c_str()));
    header.SetAuthorValue(1, new TCollection_HAsciiString(""));
    header.SetOrganizationValue(1, new TCollection_HAsciiString(""));
    header.SetOriginatingSystem(new TCollection_HAsciiString("AIO-CAD"));
    std::ostringstream out;
    if (writer.WriteStream(out) != IFSelect_RetDone) throw Error(ErrorKind::Geometry, "writing STEP failed");
    report(progress, 0.95);
    return ascii(out.str());
  } catch (const Standard_Failure& e) {
    throw Error(ErrorKind::Geometry, std::string("OCCT STEP write: ") + e.GetMessageString());
  }
}

}  // namespace aiocad::part
