// SPDX-License-Identifier: GPL-3.0-or-later
// DXF export (ADR-016): document entities through libdxfrw's writer, dxf_raw entities replayed
// with new handles. Dimensions get an anonymous block with their graphics, as AutoCAD expects.
#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <random>
#include <set>
#include <system_error>
#include <type_traits>

#include "document/geometry.h"
#include "document/schema.h"
#include "plan/to_drawing.h"
#include "draw2d/dimension.h"
#include "draw2d/linetypes.h"
#include "draw2d/patterns.h"
#include "error.h"
#include "io/atomic_file.h"
#include "io/dxf.h"
#include "io/dxf_colours.h"
#include "io/dxf_common.h"
#include "io/dxf_tokens.h"
#include "libdwgr.h"
#include "libdxfrw.h"

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace aiocad::io {

using doc::Entity;
using doc::EntityId;
using doc::Point;
using doc::Points;

namespace {

constexpr double kDegToRad = geom2d::kPi / 180.0;

template <class T>
const T* prop(const Entity& e, const char* k) {
  auto it = e.props.find(k);
  return it == e.props.end() ? nullptr : std::get_if<T>(&it->second);
}
double num(const Entity& e, const char* k, double def = 0) {
  const double* v = prop<double>(e, k);
  return v ? *v : def;
}
std::string str(const Entity& e, const char* k) {
  const std::string* v = prop<std::string>(e, k);
  return v ? *v : std::string();
}
bool flag(const Entity& e, const char* k) {
  const bool* v = prop<bool>(e, k);
  return v && *v;
}
EntityId refOf(const Entity& e, const char* k) {
  const doc::Ref* v = prop<doc::Ref>(e, k);
  return v ? v->id : doc::kNoEntity;
}

DRW::Version versionOf(const std::string& v) {
  static const std::map<std::string, DRW::Version> kV{{"AC1009", DRW::AC1009}, {"AC1015", DRW::AC1015},
                                                      {"AC1018", DRW::AC1018}, {"AC1021", DRW::AC1021},
                                                      {"AC1024", DRW::AC1024}, {"AC1027", DRW::AC1027},
                                                      {"AC1032", DRW::AC1032}};
  auto it = kV.find(v);
  if (it == kV.end()) throw Error(ErrorKind::InvalidArgument, "can't export DXF version '" + v + "'");
  return it->second;
}

// MTEXT: newlines are paragraphs; backslashes and braces are escaped.
std::string toMText(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '\n') {
      out += "\\P";
    } else if (c == '\\' || c == '{' || c == '}') {
      out.push_back('\\');
      out.push_back(c);
    } else if (c != '\r') {
      out.push_back(c);
    }
  }
  return out;
}

// W is libdxfrw's DXF writer (dxfRW) or its DWG writer (dwgRW). Entities are written by the same
// calls; tables and blocks differ, and kept DXF data (dxf_raw) is written to DXF only.
template <class W>
class Writer final : public DRW_Interface {
 public:
  static constexpr bool kDwg = std::is_same_v<W, dwgRW>;

  Writer(const doc::Document& d, DRW::Version v, const std::string& vname, DxfReport& rep,
         const std::set<EntityId>& exclude)
      : version_(v), vname_(vname), r12_(v <= DRW::AC1009), rep_(rep) {
    for (auto& e : d.snapshot()) {
      // DWG: kept DXF line types and text styles are written, other kept DXF data isn't.
      if (exclude.count(e.id) || (kDwg && e.type == "dxf_raw" && str(e, "section") != "TABLES")) {
        rep_.leftOut[e.type == "dxf_raw" ? str(e, "record") : e.type]++;
        continue;
      }
      if (e.type == "dwg_raw") {  // reserved (schema 3): import makes none
        rep_.leftOut[str(e, "record")]++;
        continue;
      }
      ents_.emplace(e.id, std::move(e));
    }
    const Entity& de = ents_.at(doc::kDocumentEntity);
    units_ = str(de, "units");
    insunits_ = dxf::insunitsOf(units_);
    s_ = 1.0 / dxf::mmPerUnit(insunits_);
    style_ = draw2d::DimStyle::of(&de);
    for (const auto& [id, e] : ents_) {
      if (e.type == "layer") layers_.push_back(id);
      if (e.type == "block") {
        if (dxf::iequals(e.name, "*Paper_Space") && !paperBlock_) {
          paperBlock_ = id;  // the active layout: written in ENTITIES with group 67 set
        } else {
          blocks_.push_back(id);
        }
      }
      if (!findTypeIsDrawable(e) && !(e.type == "dxf_raw" && isEntitySection(str(e, "section")))) continue;
      const EntityId owner = refOf(e, "owner");
      members_[owner].push_back(id);
      // R12 has no DIMENSION libdxfrw writes: the dimension is an insert of its graphics.
      if (e.type == "dimension") dimBlock_[id] = (r12_ ? "*U" : "*D") + std::to_string(++dims_);
      const std::string lt = e.type == "dxf_raw" ? std::string() : str(e, "linetype");
      if (!lt.empty()) usedTypes_.insert(lt);
    }
    for (EntityId l : layers_) usedTypes_.insert(str(ents_.at(l), "linetype"));
    for (const auto& [id, e] : ents_) {
      if (e.type != "dxf_raw") continue;
      const std::string sec = str(e, "section"), rec = str(e, "record");
      try {
        parsed_.emplace(id, dxf::parse(str(e, "data")));
      } catch (const Error&) {
        continue;  // reported when written
      }
      if (sec == "TABLES" && rec == "LTYPE") customTypes_.push_back(id);
      if (sec == "TABLES" && rec == "STYLE") styles_.push_back(id);
      if (sec == "CLASSES" && rec == "CLASS") classes_.push_back(id);
      if (sec == "OBJECTS") {
        if (rec == "GROUP") {
          groups_.push_back(id);
          if (uint32_t h = dxf::parseHandle(str(e, "handle"))) groupSources_.emplace(h, id);
          for (const auto& g : parsed_.at(id)) {
            if (g.code == 340) memberOf_[dxf::entityOfRef(g.value)].push_back(id);  // converted members
          }
        } else if (rec == "DICTIONARY" && !root_ && firstValue(id, 330) == "0") {
          root_ = id;  // the named-object dictionary: its entries join the one libdxfrw writes
        } else {
          objects_.push_back(id);
        }
      }
    }
    // Kept objects (layouts, dictionaries...) that this version can't hold.
    for (EntityId id : objects_) {
      if (r12_ || !replayable(ents_.at(id))) ++unwrittenObjects;
    }
    // The kept records that will be written under a handle references can name.
    if (!r12_) {
      for (const auto& [id, e] : ents_) {
        if (e.type != "dxf_raw" || !parsed_.count(id) || !replayable(e)) continue;
        const std::string sec = str(e, "section");
        if (sec == "OBJECTS") {
          if (id == root_ || str(e, "record") == "GROUP") continue;
        } else {
          const EntityId owner = refOf(e, "owner");
          auto o = ents_.find(owner);
          if (owner && (o == ents_.end() || o->second.type != "block")) continue;
        }
        recordCount_[str(e, "record")]++;
        if (uint32_t h = dxf::parseHandle(str(e, "handle"))) targets_.emplace(h, id);
      }
      for (const auto& [id, e] : ents_) {
        const uint32_t h = e.type == "dxf_raw" ? dxf::parseHandle(str(e, "handle")) : 0;
        if (h && !targets_.count(h)) unwritten_.insert(h);
      }
      // Layout blocks whose LAYOUT is written.
      for (const auto& [h, id] : targets_) {
        if (str(ents_.at(id), "record") != "LAYOUT") continue;
        for (const auto& g : parsed_.at(id)) {
          if (g.code == 330) laidOut_.insert(dxf::entityOfRef(g.value));
        }
      }
    }
    // Paper space layouts other than the active one are blocks whose layout says what they are:
    // without it (an AIO-CAD drawing, or a version that can't hold the layout) they're left out.
    for (auto it = blocks_.begin(); it != blocks_.end();) {
      if (dxf::istartsWith(ents_.at(*it).name, "*PAPER_SPACE") && !laidOut_.count(*it)) {
        rep_.leftOut["paper space layout"]++;
        it = blocks_.erase(it);
      } else {
        ++it;
      }
    }
  }

  static bool isEntitySection(const std::string& s) { return s == "ENTITIES" || s == "BLOCKS"; }

  std::string firstValue(EntityId id, int code) const {
    for (const auto& g : parsed_.at(id)) {
      if (g.code == code) return dxf::trimmed(g.value);
    }
    return {};
  }

  // CLASS records for the custom record types written: the kept ones, else libdxfrw's.
  std::vector<DRW_Class> dxfClasses() const {
    std::vector<DRW_Class> out;
    if (r12_) return out;
    std::set<std::string> recs, names;
    auto upper = [](std::string x) {
      for (auto& c : x) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      return x;
    };
    auto add = [&](DRW_Class c, const std::string& rec, size_t n) {
      c.recName = rec;
      c.instanceCount = static_cast<int>(std::min<size_t>(n, INT32_MAX));
      c.proxyFlag = std::clamp(c.proxyFlag, 0, 0xFFFF);
      c.wasaProxyFlag = c.wasaProxyFlag ? 1 : 0;
      c.entityFlag = c.entityFlag ? 1 : 0;
      for (const std::string* t : {&c.recName, &c.className, &c.appName}) {
        if (t->find_first_of(std::string("\r\n\0", 3)) != std::string::npos) return;
      }
      if (c.className.empty() || !recs.insert(upper(rec)).second || !names.insert(upper(c.className)).second) return;
      out.push_back(std::move(c));
    };
    for (EntityId id : classes_) {
      DRW_Class c;
      std::string rec;
      for (const auto& g : parsed_.at(id)) {
        const std::string v = dxf::trimmed(g.value);
        if (g.code == 1) rec = v;
        if (g.code == 2) c.className = v;
        if (g.code == 3) c.appName = v;
        if (g.code == 90) c.proxyFlag = static_cast<int>(std::strtol(v.c_str(), nullptr, 10));
        if (g.code == 280) c.wasaProxyFlag = v != "0";
        if (g.code == 281) c.entityFlag = v != "0";
      }
      auto n = recordCount_.find(rec);
      if (n != recordCount_.end()) add(c, rec, n->second);
    }
    for (const auto& [rec, n] : recordCount_) {
      DRW_Class c;
      if (!recs.count(upper(rec)) && dxfRW::dxfClassForRecordName(rec, c)) add(c, rec, n);
    }
    return out;
  }

  // A group's handle, reserved so that libdxfrw writes the group under it and its members'
  // reactors can name it.
  uint32_t groupHandle(EntityId id) {
    auto [it, fresh] = out_.try_emplace(id, 0);
    if (fresh) {
      it->second = w->allocHandle();
      w->reserveHandle(it->second);
    }
    return it->second;
  }

  // The handle a kept record is written under.
  uint32_t handleFor(EntityId id) {
    auto [it, fresh] = out_.try_emplace(id, 0);
    if (fresh) it->second = w->allocHandle();
    return it->second;
  }

  // A reference in kept data (dxf_common.h) as the handle its target was written under; "0"
  // if the target isn't in the file.
  std::string resolve(const std::string& v) {
    if (v.empty() || v == "0") return "0";
    if (r12_) return "0";
    uint32_t h = 0;
    if (v[0] != '~') {
      if (uint32_t src = dxf::parseHandle(v)) {
        if (auto it = targets_.find(src); it != targets_.end()) {
          h = handleFor(it->second);
        } else if (auto g = groupSources_.find(src); g != groupSources_.end()) {
          h = groupHandle(g->second);
        } else if (unwritten_.count(src)) {
          return "0";  // kept data this version can't hold: the report already counts it
        }
      }
    } else if (v.rfind(dxf::kRefLineType, 0) == 0) {
      std::string n = v.substr(std::strlen(dxf::kRefLineType));
      for (auto& c : n) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      if (n == "BYBLOCK") h = 0x14;
      if (n == "BYLAYER") h = 0x15;
      if (n == "CONTINUOUS") h = 0x16;
      for (const auto& [name, handle] : w->getWritingContext()->lineTypesMap) {
        if (!h && name == n) h = handle;
      }
    } else if (v == dxf::kRefModelSpace) {
      h = DRW::DxfModelSpaceBlockRecordHandle;
    } else if (v == dxf::kRefRoot) {
      h = 0xC;
    } else if (v == dxf::kRefGroups) {
      h = 0xD;
    } else if (v.rfind(dxf::kRefStyle, 0) == 0) {
      h = w->getTextStyleHandle(v.substr(std::strlen(dxf::kRefStyle)));
      if (!h) h = w->getTextStyleHandle("Standard");
    } else if (const EntityId id = dxf::entityOfRef(v)) {
      if (auto it = ents_.find(id); it != ents_.end()) {
        const Entity& t = it->second;
        if (t.type == "layer") {
          if (auto l = layerHandle_.find(id); l != layerHandle_.end()) h = l->second;
        } else if (t.type == "block") {
          h = id == paperBlock_ ? DRW::DxfPaperSpaceBlockRecordHandle : w->getBlockRecordHandleToWrite(t.name);
        } else if (auto x = emitted_.find(id); x != emitted_.end()) {
          h = x->second;
        }
      }
    }
    if (!h) {
      ++cleared;
      return "0";
    }
    return dxf::hexHandle(h);
  }

  W* w = nullptr;

  // --- tables
  void writeHeader(DRW_Header& h) override {
    h.addInt("$INSUNITS", insunits_, 70);
    h.addInt("$MEASUREMENT", (units_ == "in" || units_ == "ft-in") ? 0 : 1, 70);
    h.addDouble("$LTSCALE", num(ents_.at(doc::kDocumentEntity), "ltscale", 1), 40);
    h.addDouble("$DIMSCALE", 1.0, 40);
    h.addDouble("$DIMTXT", style_.textHeight * s_, 40);
    h.addDouble("$DIMASZ", style_.arrow * s_, 40);
    h.addDouble("$DIMEXO", style_.extOffset * s_, 40);
    h.addDouble("$DIMEXE", style_.extBeyond * s_, 40);
    h.addDouble("$DIMGAP", style_.textGap * s_, 40);
    h.addInt("$DIMDEC", style_.precision, 70);
    const EntityId cl = refOf(ents_.at(doc::kDocumentEntity), "current_layer");
    if (auto it = ents_.find(cl); it != ents_.end()) h.addStr("$CLAYER", it->second.name, 8);
  }

  void writeLTypes() override {
    std::set<std::string> written;
    for (const auto& t : draw2d::lineTypes()) {
      const std::string ours(t.name);
      if (ours == "continuous" || ours == "construction" || !usedTypes_.count(ours)) continue;
      std::vector<double> path;
      double total = 0;
      for (float x : t.pattern) {
        path.push_back(x * s_);
        total += std::fabs(x * s_);
      }
      DRW_LType lt;
      const std::string name = dxf::dxfLineTypeName(ours);
      lt.updateValues(name, ours, static_cast<int>(path.size()), total, path);
      if (addLType(lt)) written.insert(name);
    }
    for (EntityId id : customTypes_) {
      const Entity& e = ents_.at(id);
      std::vector<dxf::Group> g;
      try {
        g = dxf::parse(str(e, "data"));
      } catch (const Error&) {
        continue;
      }
      std::string name = e.name, desc;
      std::vector<double> path;
      double total = 0;
      for (const auto& x : g) {
        if (x.code == 2) name = x.value;
        if (x.code == 3) desc = x.value;
        if (x.code == 49) {
          const double v = std::strtod(x.value.c_str(), nullptr) * s_;
          if (std::isfinite(v)) {
            path.push_back(v);
            total += std::fabs(v);
          }
        }
      }
      if (name.empty() || written.count(name) || dxf::builtinLineType(name)) continue;
      DRW_LType lt;
      lt.updateValues(name, desc, static_cast<int>(path.size()), total, path);
      if (addLType(lt)) written.insert(name);
    }
    // Names in use without a definition (an imported file can have them): continuous.
    for (const auto& n : usedTypes_) {
      if (n.empty() || dxf::builtinLineType(n) || written.count(n)) continue;
      DRW_LType lt;
      lt.updateValues(n, "", 0, 0, {});
      if (addLType(lt)) written.insert(n);
    }
  }

  bool addLType(DRW_LType& lt) {
    if constexpr (kDwg) {
      return w->addLType(&lt);
    } else {
      return w->writeLineType(&lt);
    }
  }

  void writeLayers() override {
    for (EntityId id : layers_) {
      const Entity& e = ents_.at(id);
      DRW_Layer l;
      l.reset();
      l.name = e.name;
      const doc::Colour* c = prop<doc::Colour>(e, "colour");
      const uint32_t rgb = c ? c->rgba >> 8 : 0xFFFFFF;
      const int aci = dxf::aciOf(rgb);
      l.color = aci ? aci : 7;
      if (!aci) l.color24 = static_cast<int>(rgb);
      if (!flag(e, "visible")) l.color = -l.color;
      if (flag(e, "locked")) l.flags |= 4;
      l.lineType = lineTypeName(str(e, "linetype"), "CONTINUOUS");
      const int64_t* lw = prop<int64_t>(e, "lineweight");
      l.lWeight = DRW_LW_Conv::dxfInt2lineWidth(lw ? static_cast<int>(*lw) : -3);
      if constexpr (kDwg) {
        w->addLayer(&l);
      } else {
        // libdxfrw mints the layer's handle and doesn't return it: it is the last one minted.
        const uint32_t before = w->highWaterHandle();
        if (!w->writeLayer(&l) || r12_) continue;
        const uint32_t after = w->highWaterHandle();
        if (l.name == "0" && after == before) {
          layerHandle_[id] = 0x10;
        } else if (after > before) {
          layerHandle_[id] = after - 1;
        }
      }
    }
  }

  // Kept text styles (kept records name them), in the units of the file.
  void writeTextstyles() override {
    std::set<std::string> names;
    for (EntityId id : styles_) {
      const Entity& e = ents_.at(id);
      const double f = unitScale(e);
      if (f <= 0) continue;
      DRW_Textstyle ts;
      ts.name = e.name;
      auto num = [](const std::string& v, double fallback) {
        const double x = std::strtod(v.c_str(), nullptr);
        return std::isfinite(x) && std::fabs(x) < 1e12 ? x : fallback;
      };
      for (const auto& g : parsed_.at(id)) {
        const std::string v = dxf::trimmed(g.value);
        switch (g.code) {
          case 70: ts.flags = static_cast<int>(num(v, 0)) & 0x75; break;
          case 40: ts.height = std::max(0.0, num(v, 0) * f); break;
          case 41: ts.width = num(v, 1); break;
          case 50: ts.oblique = num(v, 0); break;
          case 71: ts.genFlag = static_cast<int>(num(v, 0)) & 0x06; break;
          case 42: ts.lastHeight = std::max(0.0, num(v, 1) * f); break;
          case 3: ts.font = g.value; break;
          case 4: ts.bigFont = g.value; break;
          case 1071: ts.fontFamily = static_cast<int>(num(v, 0)); break;
          default: break;
        }
      }
      std::string key = ts.name;
      for (auto& c : key) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      if (ts.name.empty() || !names.insert(key).second) continue;
      if constexpr (kDwg) {
        w->addTextstyle(&ts);
      } else {
        w->writeTextstyle(&ts);
      }
    }
  }
  void writeVports() override {}
  void writeDimstyles() override {}
  void writeAppId() override {
    if (r12_ || kDwg) return;
    std::set<std::string> apps;
    for (const auto& [id, e] : ents_) {
      if (e.type != "dxf_raw" || !parsed_.count(id) || !replayable(e)) continue;
      for (const auto& g : parsed_.at(id)) {
        if (g.code == 1001 && !g.value.empty() && !dxf::iequals(g.value, "ACAD")) apps.insert(g.value);
      }
    }
    for (const auto& a : apps) {
      DRW_AppId app;
      app.name = a;
      if constexpr (!kDwg) w->writeAppId(&app);
    }
  }

  // --- blocks
  void writeBlockRecords() override {
    if constexpr (!kDwg) {
      if (r12_) return;
      for (EntityId b : blocks_) w->writeBlockRecord(ents_.at(b).name);
      for (const auto& [id, name] : dimBlock_) w->writeBlockRecord(name);
    }
  }

  // Starts a block's definition; its entities follow, then closeBlock().
  bool openBlock(const std::string& name, Point base, bool anonymous) {
    if constexpr (kDwg) {
      const uint32_t h = w->defineBlock(name, coord(base), insunits_);
      return h && w->beginBlockContent(h);
    } else {
      DRW_Block blk;
      blk.name = name;
      blk.basePoint = coord(base);
      if (anonymous) blk.flags = 1;
      return w->writeBlock(&blk);
    }
  }
  void closeBlock() {
    if constexpr (kDwg) w->endBlockContent();
  }

  void writeBlocks() override {
    for (EntityId b : blocks_) {
      const Entity& e = ents_.at(b);
      const Point* base = prop<Point>(e, "base");
      const bool anonymous = !e.name.empty() && e.name[0] == '*' && !dxf::istartsWith(e.name, "*PAPER_SPACE");
      if (!openBlock(e.name, base ? *base : Point{}, anonymous)) continue;
      owner_ = e.name;
      writeMembers(b);
      owner_.clear();
      closeBlock();
    }
    // Dimension graphics.
    for (const auto& [id, name] : dimBlock_) {
      const Entity& dim = ents_.at(id);
      if (!openBlock(name, Point{}, true)) continue;
      owner_ = name;
      std::vector<Entity> texts;
      const double tol = std::max(style_.arrow / 20, 1e-3);
      for (const auto& st : draw2d::dimensionStrokes(dim, style_, tol, &texts)) {
        if (st.size() < 2) continue;
        const Common common = commonOf(dim);
        if (st.size() == 2 || r12_) {
          for (size_t i = 0; i + 1 < st.size(); ++i) {
            DRW_Line l;
            copyCommon(common, l);
            l.basePoint = coord(Point{st[i].x, st[i].y});
            l.secPoint = coord(Point{st[i + 1].x, st[i + 1].y});
            w->writeLine(&l);
          }
          continue;
        }
        DRW_LWPolyline pl;
        copyCommon(common, pl);
        for (const auto& p : st) pl.vertlist.push_back(std::make_shared<DRW_Vertex2D>(p.x * s_, p.y * s_, 0));
        pl.vertexnum = static_cast<int>(pl.vertlist.size());
        w->writeLWPolyline(&pl);
      }
      for (auto& t : texts) {
        t.props["layer"] = dim.props.at("layer");
        t.props["colour"] = dim.props.at("colour");
        writeText(t, commonOf(dim));
      }
      owner_.clear();
      closeBlock();
    }
  }

  void writeEntities() override {
    writeMembers(doc::kNoEntity);
    if (paperBlock_) {
      paper_ = true;
      writeMembers(paperBlock_);
      paper_ = false;
    }
    if constexpr (kDwg) {
      return;
    } else {
      writeGroupsAndRoot();
    }
  }

  void writeGroupsAndRoot() {
    if (r12_) return;
    // The OBJECTS section's dictionaries and groups, which libdxfrw writes: now that every
    // entity has its handle.
    std::vector<DRW_Group> groups;
    for (EntityId id : groups_) {
      DRW_Group g;
      g.name = ents_.at(id).name;
      g.handle = groupHandle(id);
      for (const auto& x : parsed_.at(id)) {
        const std::string v = dxf::trimmed(x.value);
        if (x.code == 300) g.m_description = x.value;
        if (x.code == 70) g.m_isUnnamed = v == "1";
        if (x.code == 71) g.m_selectable = v != "0";
        if (x.code != 340) continue;
        const uint32_t h = dxf::parseHandle(resolve(x.value));
        if (!h) continue;
        g.m_entityHandles.push_back(h);
        w->bindSourceEntityHandle(h, h);  // libdxfrw writes the members it knows
      }
      if (g.name.empty()) g.name = "*A" + std::to_string(groups.size() + 1);
      groups.push_back(std::move(g));
    }
    w->setGroups(groups);
    if (root_) {
      std::vector<std::pair<std::string, std::string>> entries;
      std::set<std::string> names{"ACAD_GROUP"};
      std::string name;
      for (const auto& g : parsed_.at(root_)) {
        if (g.code == 3) name = g.value;
        if ((g.code != 350 && g.code != 360) || name.empty()) continue;
        if (g.value != dxf::kRefGroups && !names.count(name)) {
          const std::string h = resolve(g.value);
          if (h != "0") {
            names.insert(name);
            entries.emplace_back(name, h);
          }
        }
        name.clear();
      }
      w->setRootDictEntries(entries);
    }
  }

  void writeObjects() override {
    if constexpr (!kDwg) {
      for (EntityId id : objects_) replay(ents_.at(id));
    }
  }

  // --- reader side: unused
  void addHeader(const DRW_Header*) override {}
  void addLType(const DRW_LType&) override {}
  void addLayer(const DRW_Layer&) override {}
  void addDimStyle(const DRW_Dimstyle&) override {}
  void addVport(const DRW_Vport&) override {}
  void addTextStyle(const DRW_Textstyle&) override {}
  void addAppId(const DRW_AppId&) override {}
  void addBlock(const DRW_Block&) override {}
  void setBlock(int) override {}
  void endBlock() override {}
  void addPoint(const DRW_Point&) override {}
  void addLine(const DRW_Line&) override {}
  void addRay(const DRW_Ray&) override {}
  void addXline(const DRW_Xline&) override {}
  void addArc(const DRW_Arc&) override {}
  void addCircle(const DRW_Circle&) override {}
  void addEllipse(const DRW_Ellipse&) override {}
  void addLWPolyline(const DRW_LWPolyline&) override {}
  void addPolyline(const DRW_Polyline&) override {}
  void addSpline(const DRW_Spline*) override {}
  void addKnot(const DRW_Entity&) override {}
  void addInsert(const DRW_Insert&) override {}
  void addTrace(const DRW_Trace&) override {}
  void add3dFace(const DRW_3Dface&) override {}
  void addSolid(const DRW_Solid&) override {}
  void addMText(const DRW_MText&) override {}
  void addText(const DRW_Text&) override {}
  void addDimAlign(const DRW_DimAligned*) override {}
  void addDimLinear(const DRW_DimLinear*) override {}
  void addDimRadial(const DRW_DimRadial*) override {}
  void addDimDiametric(const DRW_DimDiametric*) override {}
  void addDimAngular(const DRW_DimAngular*) override {}
  void addDimAngular3P(const DRW_DimAngular3p*) override {}
  void addDimOrdinate(const DRW_DimOrdinate*) override {}
  void addDimArc(const DRW_DimArc*) override {}
  void addLeader(const DRW_Leader*) override {}
  void addHatch(const DRW_Hatch*) override {}
  void addViewport(const DRW_Viewport&) override {}
  void addImage(const DRW_Image*) override {}
  void linkImage(const DRW_ImageDef*) override {}
  void addComment(const char*) override {}
  void addPlotSettings(const DRW_PlotSettings*) override {}

  size_t written = 0, construction = 0, incompatible = 0;
  size_t unwrittenObjects = 0;  // kept OBJECTS records this version can't hold
  size_t cleared = 0;                  // references whose target isn't written
  EntityId failed = doc::kNoEntity;    // a kept record libdxfrw refused

  // An entity write's result, noting the handle libdxfrw gave the (first) entity written.
  template <class D>
  bool noted(bool ok, const D& d) {
    if (ok && !lastHandle_) lastHandle_ = d.handle;
    return ok;
  }

 private:
  static bool findTypeIsDrawable(const Entity& e) {
    const doc::TypeSpec* t = doc::findType(e.type);
    return t && t->drawable2d;
  }

  DRW_Coord coord(Point p) const { return DRW_Coord(p.x * s_, p.y * s_, 0); }
  DRW_Coord coord(const doc::PointW& p) const { return DRW_Coord(p.x * s_, p.y * s_, 0); }

  // The style every DXF entity has (DRW_Entity is abstract).
  struct Common {
    std::string layer, lineType;
    int color = 256, color24 = -1;
    DRW_LW_Conv::lineWidth lWeight = DRW_LW_Conv::widthByLayer;
  };

  std::string lineTypeName(const std::string& t, const char* empty) const {
    if (t.empty()) return empty;
    if (t == "continuous") return "CONTINUOUS";
    if (auto b = dxf::builtinLineType(t); b && *b == t) return dxf::dxfLineTypeName(t);
    return t;
  }

  Common commonOf(const Entity& e) const {
    Common c;
    auto it = ents_.find(refOf(e, "layer"));
    c.layer = it != ents_.end() ? it->second.name : "0";
    const doc::Colour* col = prop<doc::Colour>(e, "colour");
    if (!col || col->rgba == 0) {
      c.color = 256;  // by layer
    } else {
      const uint32_t rgb = col->rgba >> 8;
      const int aci = dxf::aciOf(rgb);
      c.color = aci ? aci : 7;
      if (!aci && !r12_) c.color24 = static_cast<int>(rgb);
    }
    c.lineType = lineTypeName(str(e, "linetype"), "BYLAYER");
    const int64_t* lw = prop<int64_t>(e, "lineweight");
    c.lWeight = DRW_LW_Conv::dxfInt2lineWidth(lw ? static_cast<int>(*lw) : -1);
    return c;
  }
  void copyCommon(const Common& c, DRW_Entity& e) const {
    e.space = paper_ ? DRW::PaperSpace : DRW::ModelSpace;
    if constexpr (!kDwg) {
      if (auto g = memberOf_.find(currentId_); currentId_ && !lastHandle_ && g != memberOf_.end() && !r12_) {
        for (EntityId group : g->second) e.reactorHandles.push_back(const_cast<Writer*>(this)->groupHandle(group));
      }
    }
    e.layer = c.layer;
    e.color = c.color;
    e.color24 = c.color24;
    e.lineType = c.lineType;
    e.lWeight = c.lWeight;
  }

  void writeMembers(EntityId owner) {
    auto it = members_.find(owner);
    if (it == members_.end()) return;
    for (EntityId id : it->second) {
      const Entity& e = ents_.at(id);
      if (e.type == "dxf_raw") {
        if constexpr (!kDwg) replay(e);
        continue;
      }
      if (flag(e, "construction")) ++construction;
      lastHandle_ = 0;
      currentId_ = id;
      const bool ok = writeEntity(e);
      currentId_ = doc::kNoEntity;
      if (ok) {
        if (lastHandle_) emitted_[id] = lastHandle_;
        ++written;
      } else {
        rep_.leftOut[e.type]++;
      }
    }
  }

  bool writeEntity(const Entity& e) {
    const Common c = commonOf(e);
    const std::string& t = e.type;
    if (t == "point") {
      DRW_Point p;
      copyCommon(c, p);
      p.basePoint = coord(*prop<Point>(e, "position"));
      return noted(w->writePoint(&p), p);
    }
    if (t == "line") {
      DRW_Line l;
      copyCommon(c, l);
      l.basePoint = coord(*prop<Point>(e, "start"));
      l.secPoint = coord(*prop<Point>(e, "end"));
      return noted(w->writeLine(&l), l);
    }
    if (t == "circle") {
      DRW_Circle k;
      copyCommon(c, k);
      k.basePoint = coord(*prop<Point>(e, "centre"));
      k.radious = num(e, "radius") * s_;
      return noted(w->writeCircle(&k), k);
    }
    if (t == "arc") {
      DRW_Arc a;
      copyCommon(c, a);
      a.basePoint = coord(*prop<Point>(e, "centre"));
      a.radious = num(e, "radius") * s_;
      a.staangle = num(e, "start_angle") * kDegToRad;
      a.endangle = num(e, "end_angle") * kDegToRad;
      return noted(w->writeArc(&a), a);
    }
    if (t == "ellipse" && !r12_) {
      DRW_Ellipse el;
      copyCommon(c, el);
      el.basePoint = coord(*prop<Point>(e, "centre"));
      el.secPoint = coord(*prop<Point>(e, "major"));
      el.ratio = num(e, "ratio");
      el.staparam = num(e, "start_param") * kDegToRad;
      el.endparam = num(e, "end_param") * kDegToRad;
      if (std::fabs(num(e, "end_param") - num(e, "start_param")) >= 360) {
        el.staparam = 0;
        el.endparam = 2 * geom2d::kPi;
      }
      return noted(w->writeEllipse(&el), el);
    }
    if (t == "spline" && !r12_) {
      DRW_Spline sp;
      copyCommon(c, sp);
      sp.degree = static_cast<int>(*prop<int64_t>(e, "degree"));
      const Points& poles = *prop<Points>(e, "poles");
      bool rational = false;
      for (const auto& p : poles) {
        sp.controllist.push_back(std::make_shared<DRW_Coord>(p.x * s_, p.y * s_, 0));
        sp.weightlist.push_back(p.w);
        rational = rational || p.w != 1;
      }
      if (!rational) sp.weightlist.clear();
      for (double k : *prop<doc::Numbers>(e, "knots")) sp.knotslist.push_back(k);
      for (const auto& p : *prop<Points>(e, "fit")) sp.fitlist.push_back(std::make_shared<DRW_Coord>(p.x * s_, p.y * s_, 0));
      sp.flags = 8 | (flag(e, "closed") ? 1 : 0) | (rational ? 4 : 0);
      sp.nknots = static_cast<int>(sp.knotslist.size());
      sp.ncontrol = static_cast<int>(sp.controllist.size());
      sp.nfit = static_cast<int>(sp.fitlist.size());
      sp.normalVec = DRW_Coord(0, 0, 1);
      if constexpr (kDwg) {
        // DWG holds a spline's fit data or its control points, not both: the poles are the curve.
        if (!sp.controllist.empty()) {
          sp.fitlist.clear();
          sp.nfit = 0;
        }
      }
      return noted(w->writeSpline(&sp), sp);
    }
    if (t == "ellipse" || t == "spline") {
      // R12 has neither: a polyline through the curve.
      const auto pts = geom2d::tessellate(doc::toCurve(e), 0.01 / s_);  // 0.01 drawing units
      DRW_Polyline pl;
      copyCommon(c, pl);
      for (const auto& p : pts) pl.addVertex(DRW_Vertex(p.x * s_, p.y * s_, 0, 0));
      return noted(w->writePolyline(&pl), pl);
    }
    if (t == "polyline") {
      const Points& v = *prop<Points>(e, "vertices");
      const double width = num(e, "width") * s_;
      if (r12_) {
        DRW_Polyline pl;
        copyCommon(c, pl);
        pl.flags = flag(e, "closed") ? 1 : 0;
        pl.defstawidth = pl.defendwidth = width;
        for (const auto& p : v) {
          DRW_Vertex vx(p.x * s_, p.y * s_, 0, p.w);
          vx.stawidth = vx.endwidth = width;
          pl.addVertex(vx);
        }
        return noted(w->writePolyline(&pl), pl);
      }
      DRW_LWPolyline pl;
      copyCommon(c, pl);
      for (const auto& p : v) pl.vertlist.push_back(std::make_shared<DRW_Vertex2D>(p.x * s_, p.y * s_, p.w));
      pl.vertexnum = static_cast<int>(pl.vertlist.size());
      pl.flags = flag(e, "closed") ? 1 : 0;
      pl.width = width;
      return noted(w->writeLWPolyline(&pl), pl);
    }
    if (t == "text") return writeText(e, c);
    if (t == "insert") {
      auto b = ents_.find(refOf(e, "block"));
      if (b == ents_.end()) return false;
      DRW_Insert in;
      copyCommon(c, in);
      in.name = b->second.name;
      in.basePoint = coord(*prop<Point>(e, "position"));
      in.xscale = num(e, "scale_x", 1);
      in.yscale = num(e, "scale_y", 1);
      in.zscale = 1;
      in.angle = num(e, "rotation") * kDegToRad;
      return noted(w->writeInsert(&in), in);
    }
    if (t == "dimension") return writeDimension(e, c);
    if (t == "hatch" && !r12_) return writeHatch(e, c);  // R12 has no HATCH
    return false;
  }

  bool writeHatch(const Entity& e, const Common& c) {
    DRW_Hatch h;
    copyCommon(c, h);
    const std::string pattern = str(e, "pattern");
    const bool solid = pattern.empty() || pattern == "SOLID";
    h.name = solid ? "SOLID" : pattern;
    h.solid = solid ? 1 : 0;
    h.associative = 0;
    h.hstyle = 0;  // odd parity, as AIO-CAD fills
    h.scale = num(e, "scale", 1);
    h.angle = num(e, "angle") * kDegToRad;
    h.extPoint = DRW_Coord(0, 0, 1);
    const Points& v = *prop<Points>(e, "vertices");
    size_t at = 0;
    for (double n : *prop<doc::Numbers>(e, "loops")) {
      auto loop = std::make_shared<DRW_HatchLoop>(at == 0 ? (2 | 1) : 2);  // polyline (+ external)
      auto pl = std::make_shared<DRW_LWPolyline>();
      for (size_t i = 0; i < size_t(n) && at < v.size(); ++i, ++at) {
        pl->vertlist.push_back(std::make_shared<DRW_Vertex2D>(v[at].x * s_, v[at].y * s_, v[at].w));
      }
      pl->vertexnum = static_cast<int>(pl->vertlist.size());
      pl->flags = 1;
      loop->objlist.push_back(pl);
      loop->update();
      h.looplist.push_back(loop);
    }
    h.loopsnum = static_cast<int>(h.looplist.size());
    if (!solid) {
      // The hatch's own lines (from DXF: predefined), else the named pattern's (custom).
      std::vector<draw2d::PatternFamily> families = draw2d::parsePatternLines(*prop<doc::Numbers>(e, "pattern_lines"));
      h.hpattern = 1;
      if (families.empty()) {
        if (const draw2d::HatchPattern* hp = draw2d::hatchPattern(pattern)) {
          families = draw2d::placed(hp->families, h.scale > 0 ? h.scale : 1.0, num(e, "angle"));
          h.hpattern = 2;
        }
      }
      for (const auto& f : families) {
        DRW_Hatch::PatternLine l;
        l.angle = f.angle * kDegToRad;
        l.baseX = f.base.x * s_;
        l.baseY = f.base.y * s_;
        l.offsetX = f.offset.x * s_;
        l.offsetY = f.offset.y * s_;
        for (double x : f.dashes) l.dashList.push_back(x * s_);
        h.patternLines.push_back(std::move(l));
      }
      h.deflines = static_cast<int>(h.patternLines.size());
    }
    return noted(w->writeHatch(&h), h);
  }

  bool writeText(const Entity& e, const Common& c) {
    const std::string text = str(e, "text");
    const Point pos = *prop<Point>(e, "position");
    const std::string ha = str(e, "halign"), va = str(e, "valign");
    if (flag(e, "multiline") && !r12_) {
      DRW_MText m;
      copyCommon(c, m);
      m.text = toMText(text);
      m.basePoint = coord(pos);
      m.height = num(e, "height") * s_;
      m.angle = num(e, "rotation");
      m.widthscale = num(e, "width") * s_;
      m.style = "Standard";
      const int col = ha == "center" ? 1 : ha == "right" ? 2 : 0;
      const int row = va == "middle" ? 1 : (va == "bottom" || va == "baseline") ? 2 : 0;
      m.textgen = row * 3 + col + 1;
      m.interlin = 1;
      return noted(w->writeMText(&m), m);
    }
    // TEXT (one per line in R12).
    const double h = num(e, "height") * s_, rot = num(e, "rotation");
    size_t start = 0, line = 0;
    bool ok = true;
    while (start <= text.size()) {
      size_t end = text.find('\n', start);
      if (end == std::string::npos) end = text.size();
      const std::string part = text.substr(start, end - start);
      if (!part.empty()) {
        DRW_Text t;
        copyCommon(c, t);
        t.text = part;
        t.height = h;
        t.angle = rot;
        t.style = "Standard";
        const double down = line * h * 1.666 / s_;  // AutoCAD's default line spacing
        const Point p{pos.x + std::sin(rot * kDegToRad) * down, pos.y - std::cos(rot * kDegToRad) * down};
        t.basePoint = t.secPoint = coord(p);
        t.alignH = ha == "center" ? DRW_Text::HCenter : ha == "right" ? DRW_Text::HRight : DRW_Text::HLeft;
        t.alignV = va == "bottom" ? DRW_Text::VBottom
                   : va == "middle" ? DRW_Text::VMiddle
                   : va == "top"    ? DRW_Text::VTop
                                    : DRW_Text::VBaseLine;
        ok = noted(w->writeText(&t), t) && ok;
      }
      ++line;
      start = end + 1;
    }
    return ok;
  }

  bool writeDimension(const Entity& e, const Common& c) {
    if (r12_) {
      DRW_Insert in;
      copyCommon(c, in);
      in.name = dimBlock_.at(e.id);
      in.basePoint = DRW_Coord(0, 0, 0);
      in.xscale = in.yscale = in.zscale = 1;
      in.angle = 0;
      return noted(w->writeInsert(&in), in);
    }
    const Points& p = *prop<Points>(e, "points");
    const std::string kind = str(e, "kind");
    std::vector<Entity> texts;
    draw2d::dimensionStrokes(e, style_, 1.0, &texts);
    const Point tp = texts.empty() ? Point{p.back().x, p.back().y} : *prop<Point>(texts.front(), "position");
    std::string text = str(e, "text");
    // Group 70: the kind, and 32: the block is this dimension's alone.
    auto fillCommon = [&](DRW_Dimension& d, int type) {
      copyCommon(c, d);
      d.type = type | 32;
      d.setName(dimBlock_.at(e.id));
      d.setStyle("Standard");
      d.setText(text);
      d.setTextPoint(coord(tp));
    };
    if (kind == "linear" || kind == "aligned") {
      if (p.size() < 3) return false;
      if (kind == "linear") {
        DRW_DimLinear d;
        fillCommon(d, 0);
        d.setDef1Point(coord(p[0]));
        d.setDef2Point(coord(p[1]));
        d.setDefPoint(coord(dimLinePoint(e)));
        d.setAngle(num(e, "rotation"));
        return noted(w->writeDimension(&d), d);
      }
      DRW_DimAligned d;
      fillCommon(d, 1);
      d.setDef1Point(coord(p[0]));
      d.setDef2Point(coord(p[1]));
      d.setDefPoint(coord(dimLinePoint(e)));
      return noted(w->writeDimension(&d), d);
    }
    if (kind == "radial") {
      DRW_DimRadial d;
      fillCommon(d, 4);
      d.setCenterPoint(coord(p[0]));
      d.setDiameterPoint(coord(p[1]));
      return noted(w->writeDimension(&d), d);
    }
    if (kind == "diameter") {
      DRW_DimDiametric d;
      fillCommon(d, 3);
      d.setDiameter2Point(coord(p[0]));
      d.setDiameter1Point(coord(p[1]));
      return noted(w->writeDimension(&d), d);
    }
    if (kind == "angular" && p.size() >= 4) {
      // The two-line form (type 2), both lines from the vertex: more readers draw it than the
      // three-point form (LibreCAD 2.2 draws no three-point angular dimensions).
      DRW_DimAngular d;
      fillCommon(d, 2);
      d.setFirstLine1(coord(p[0]));
      d.setFirstLine2(coord(p[1]));
      d.setSecondLine1(coord(p[0]));
      d.setSecondLine2(coord(p[2]));
      d.setDimPoint(coord(p[3]));
      return noted(w->writeDimension(&d), d);
    }
    return false;
  }

  // DXF's definition point of a linear or aligned dimension is where the dimension line meets
  // the second extension line.
  static Point dimLinePoint(const Entity& e) {
    const Points& p = *prop<Points>(e, "points");
    const geom2d::Vec2 p0{p[0].x, p[0].y}, p1{p[1].x, p[1].y}, p2{p[2].x, p[2].y};
    const geom2d::Vec2 u = str(e, "kind") == "linear" ? geom2d::polar(num(e, "rotation") * kDegToRad)
                                                      : geom2d::unit(p1 - p0);
    const geom2d::Vec2 r = p2 - u * geom2d::dot(p2 - p1, u);  // p2 moved along the line to p1's
    return {r.x, r.y};
  }

  // ---- dxf_raw
  // Drawing units per unit of the kept data; 0 if its header is missing.
  double unitScale(const Entity& e) const {
    const std::string data = str(e, "data");
    if (data.rfind("999\n", 0) != 0) return 0;
    const size_t nl = data.find('\n', 4);
    auto o = dxf::parseRawHeader(std::string_view(data).substr(4, nl == std::string::npos ? 0 : nl - 4));
    return o ? o->mmPerUnit * s_ : 0;
  }

  bool replayable(const Entity& e) const {
    const std::string section = str(e, "section");
    if (section != "ENTITIES" && section != "BLOCKS" && section != "OBJECTS") return false;
    const std::string data = str(e, "data");
    if (data.rfind("999\n", 0) != 0) return false;
    const size_t nl = data.find('\n', 4);
    auto o = dxf::parseRawHeader(std::string_view(data).substr(4, nl == std::string::npos ? 0 : nl - 4));
    if (!o) return false;
    const bool srcR12 = o->version < "AC1012";
    if (srcR12 != r12_) return false;
    if (!r12_ && o->version > vname_) return false;
    return std::fabs(o->mmPerUnit * s_ - 1) < 1e-9;
  }

  void replay(const Entity& e) {
    const std::string record = str(e, "record");
    const bool object = str(e, "section") == "OBJECTS";
    if (!replayable(e)) {
      rep_.leftOut[record]++;
      ++incompatible;
      return;
    }
    auto parsed = parsed_.find(e.id);
    if (parsed == parsed_.end()) {
      rep_.leftOut[record]++;
      return;
    }
    std::vector<dxf::Group> groups = parsed->second;
    auto layer = ents_.find(refOf(e, "layer"));
    const std::string layerName = layer != ents_.end() ? layer->second.name : "0";
    const std::string ownerHex =
        paper_ ? w->toHexStrHandle(DRW::DxfPaperSpaceBlockRecordHandle)
        : owner_.empty() ? w->toHexStrHandle(DRW::DxfModelSpaceBlockRecordHandle)
                         : w->toHexStrHandle(w->getBlockRecordHandleToWrite(owner_));
    const bool dictionary = object && (record == "DICTIONARY" || record == "ACDBDICTIONARYWDFLT");
    // Split into the record and its subrecords (a mesh's VERTEX and SEQEND records).
    std::vector<std::pair<std::string, std::vector<dxf::Group>>> recs{{record, {}}};
    for (auto& g : groups) {
      if (g.code == 999) continue;
      if (g.code == 0) {
        recs.push_back({g.value, {}});
        continue;
      }
      recs.back().second.push_back(std::move(g));
    }
    std::string parentHex;
    bool ok = true;
    for (size_t i = 0; i < recs.size(); ++i) {
      DRW_RawDxfObject obj;
      obj.name = recs[i].first;
      obj.m_version = DRW::UNKNOWNV;
      obj.hasRawValues = true;
      std::vector<dxf::Group> gs;
      const std::string handle = r12_ ? std::string() : dxf::hexHandle(i == 0 ? handleFor(e.id) : w->allocHandle());
      if (!r12_) {
        gs.push_back({5, handle});
        if (!object) gs.push_back({330, i == 0 ? ownerHex : parentHex});
      }
      int braces = 0;
      size_t entryName = SIZE_MAX;  // a dictionary entry's name, left out with its handle
      for (auto& g : recs[i].second) {
        if (g.code == 5) continue;
        if (g.code == 8 && !object) g.value = layerName;
        if (g.code == 102) {
          if (!g.value.empty() && g.value[0] == '{') {
            ++braces;
          } else if (braces > 0) {
            --braces;
            if (!gs.empty() && gs.back().code == 102 && !gs.back().value.empty() && gs.back().value[0] == '{') {
              gs.pop_back();  // an application group with nothing left in it
              continue;
            }
          }
          gs.push_back(std::move(g));
          continue;
        }
        if (dictionary && g.code == 3) entryName = gs.size();
        if (dxf::valueType(g.code) == dxf::ValueType::Handle) {
          g.value = resolve(g.value);
          if (g.value == "0") {
            if (braces > 0) continue;  // a reactor or extension dictionary that isn't written
            if (dictionary && (g.code == 350 || g.code == 360) && entryName == gs.size() - 1) {
              gs.pop_back();
              entryName = SIZE_MAX;
              continue;
            }
          }
        }
        gs.push_back(std::move(g));
      }
      if (i == 0) parentHex = handle;
      for (const auto& g : gs) {
        obj.groups.emplace_back(g.code, g.value);
        obj.rawValues.push_back(g.value);
      }
      if (!w->writeRawDxfObject(&obj)) {
        ok = false;
        failed = e.id;  // libdxfrw stops the write: exportDxf writes again without it
        break;
      }
    }
    if (ok) {
      ++written;
    } else {
      rep_.leftOut[record]++;
    }
  }

  std::map<EntityId, Entity> ents_;
  DRW::Version version_;
  std::string vname_;
  bool r12_;
  DxfReport& rep_;
  std::string units_;
  int insunits_ = 4;
  double s_ = 1;  // drawing units per mm
  draw2d::DimStyle style_;
  std::vector<EntityId> layers_, blocks_, customTypes_, styles_, classes_, groups_, objects_;
  EntityId root_ = doc::kNoEntity, paperBlock_ = doc::kNoEntity;
  std::map<EntityId, std::vector<dxf::Group>> parsed_;  // kept records' data
  std::map<uint32_t, EntityId> targets_;   // kept records written, by their original handle
  std::map<std::string, size_t> recordCount_;  // ... by record type
  std::map<uint32_t, EntityId> groupSources_;  // kept groups, by original handle
  std::map<EntityId, std::vector<EntityId>> memberOf_;  // converted entities' groups
  EntityId currentId_ = doc::kNoEntity;      // the converted entity being written
  std::set<uint32_t> unwritten_;             // kept records not written, by original handle
  std::set<EntityId> laidOut_;               // paper space blocks whose LAYOUT is written
  std::map<EntityId, uint32_t> out_;       // ... the handles they are written under
  std::map<EntityId, uint32_t> emitted_;   // converted entities' handles
  std::map<EntityId, uint32_t> layerHandle_;
  uint32_t lastHandle_ = 0;
  bool paper_ = false;  // writing the active paper space layout
  std::map<EntityId, std::vector<EntityId>> members_;  // owner block (0: model space) -> entities
  std::map<EntityId, std::string> dimBlock_;
  std::set<std::string> usedTypes_;
  size_t dims_ = 0;
  std::string owner_;  // the block being written, "" for model space
};

std::filesystem::path pathOf(const std::string& utf8) {
  return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

}  // namespace

#if defined(_WIN32)
namespace {

bool isAscii(const std::filesystem::path& p) {
  for (wchar_t c : p.native()) {
    if (c >= 0x80) return false;
  }
  return true;
}

// The target's folder, the temporary folder or the temporary folder's 8.3 short name, whichever
// is first to be ASCII.
std::filesystem::path asciiFolder(const std::filesystem::path& target) {
  if (isAscii(target)) return target;
  std::error_code ec;
  const std::filesystem::path tmp = std::filesystem::temp_directory_path(ec);
  if (!ec && isAscii(tmp)) return tmp;
  if (!ec) {
    std::wstring shortName(MAX_PATH, L'\0');
    const DWORD n = GetShortPathNameW(tmp.c_str(), shortName.data(), static_cast<DWORD>(shortName.size()));
    if (n > 0 && n < shortName.size()) {
      shortName.resize(n);
      if (isAscii(shortName)) return shortName;
    }
  }
  throw Error(ErrorKind::Io, "couldn't find a folder with an ASCII path to write the DXF file in");
}

}  // namespace
#endif

namespace {

DRW::Version dwgVersionOf(const std::string& v) {
  static const std::map<std::string, DRW::Version> kV{{"AC1015", DRW::AC1015}, {"AC1018", DRW::AC1018},
                                                      {"AC1021", DRW::AC1021}, {"AC1024", DRW::AC1024},
                                                      {"AC1027", DRW::AC1027}, {"AC1032", DRW::AC1032}};
  auto it = kV.find(v);
  if (it == kV.end()) throw Error(ErrorKind::InvalidArgument, "can't export DWG version '" + v + "'");
  return it->second;
}

// Writes with libdxfrw's DXF writer (dxfRW) or DWG writer (dwgRW).
template <class W>
DxfReport exportWith(const doc::Document& d, const std::string& path, const std::string& version) {
  constexpr bool kDwg = std::is_same_v<W, dwgRW>;
  const char* kind = kDwg ? "DWG" : "DXF";
  const DRW::Version v = kDwg ? dwgVersionOf(version) : versionOf(version);
  // A plan is written as its drawing (Plan to Draft): other programs see lines, hatches, text...
  if (std::vector<doc::Entity> all = d.snapshot(); plan::hasPlanObjects(all)) {
    const plan::DrawingExport x = plan::asDrawing(std::move(all), d.nextId());
    DxfReport rep = exportWith<W>(*x.document, path, version);
    rep.notes.insert(rep.notes.begin(),
                     dxf::counted(x.planObjects, "plan object was", "plan objects were") + " written as " +
                         dxf::counted(x.entities, "drawing entity", "drawing entities") +
                         " (lines, arcs, hatches, text and dimensions) on the A-WALL, A-DOOR, A-GLAZ... layers.");
    return rep;
  }

  // libdxfrw opens a narrow path, which Windows reads in the ANSI code page. So write a temporary
  // file in a folder whose path is ASCII, then publish its bytes to the UTF-8 path atomically.
  std::filesystem::path dir = pathOf(path).parent_path();
  if (dir.empty()) dir = ".";
#if defined(_WIN32)
  dir = asciiFolder(dir);
#endif
  // The name is random: another copy of the app may be exporting to the same folder.
  std::random_device random;
  const uint64_t unique = uint64_t(random()) << 32 | random();
  const std::filesystem::path tmp = dir / ("aiocad-export-" + std::to_string(unique) + ".tmp");
  struct Remove {
    std::filesystem::path p;
    ~Remove() {
      std::error_code e;
      std::filesystem::remove(p, e);
    }
  } cleanup{tmp};

  // A kept record libdxfrw refuses stops the write: write again without it (it is reported).
  std::set<EntityId> exclude;
  for (;;) {
    DxfReport rep;
    rep.version = version;
    Writer<W> wr(d, v, version, rep, exclude);
    bool ok;
    DRW::error error;
    {
      W rw(tmp.string().c_str());
      wr.w = &rw;
      if constexpr (!kDwg) rw.setDxfClasses(wr.dxfClasses());
      ok = rw.write(&wr, v, false);
      error = rw.getError();
      if constexpr (kDwg) {
        for (const auto& [what, n] : rw.leftOut()) rep.leftOut[what] += n;
      }
    }
    if (!ok) {
      if (wr.failed && exclude.size() < 64 && exclude.insert(wr.failed).second) continue;
      throw Error(ErrorKind::Io, std::string("couldn't write the ") + kind + " file (libdxfrw error " +
                                     std::to_string(static_cast<int>(error)) + ")");
    }
    const std::u8string tmp8 = tmp.u8string();
    writeFileAtomically(path, readFile(std::string(tmp8.begin(), tmp8.end()), kMaxDxfBytes * 2));
    rep.converted = wr.written;
    if (wr.incompatible) {
      rep.notes.push_back(dxf::counted(wr.incompatible, "item of DXF data kept from an imported file wasn't",
                                       "items of DXF data kept from an imported file weren't") +
                          " written: kept data can only be written in its file's DXF version (or a later one) and units.");
    }
    if (wr.unwrittenObjects) {
      rep.notes.push_back(dxf::counted(wr.unwrittenObjects, "supporting record (layouts, dictionaries, styles...)",
                                       "supporting records (layouts, dictionaries, styles...)") +
                          " kept from an imported file can't be written in " +
                          (version == "AC1009" ? std::string("R12") : "this DXF version") +
                          ": the file's own version (or a later one) keeps them.");
    }
    if (wr.cleared) {
      rep.notes.push_back(dxf::counted(wr.cleared, "reference in kept DXF data names something",
                                       "references in kept DXF data name things") +
                          " no longer in the drawing (or not written): written as none.");
    }
    if (wr.construction) {
      rep.notes.push_back(dxf::counted(wr.construction, "construction entity was", "construction entities were") +
                          " written as ordinary geometry.");
    }
    if constexpr (kDwg) {
      size_t kept = 0;
      for (const auto& e : d.snapshot()) kept += e.type == "dxf_raw" && str(e, "section") != "TABLES";
      if (kept) {
        rep.notes.push_back(dxf::counted(kept, "item of DXF data kept from an imported DXF file isn't",
                                         "items of DXF data kept from an imported DXF file aren't") +
                            " written to DWG: export as DXF to keep them.");
      }
      rep.notes.push_back("DWG export is experimental: check the file in the program it is for.");
    }
    return rep;
  }
}

}  // namespace

namespace {

// Constraints stay behind: the file has the drawing as they left it.
DxfReport noteRules(const doc::Document& d, DxfReport rep) {
  size_t rules = 0, driving = 0;
  for (const auto& e : d.snapshot()) {
    rules += e.type == "constraint";
    driving += e.type == "dimension" && flag(e, "driving");
  }
  if (rules) {
    rep.notes.push_back(dxf::counted(rules, "constraint wasn't", "constraints weren't") +
                        " written. The geometry is as they left it; save as .aiocad to keep them.");
  }
  if (driving) {
    rep.notes.push_back(dxf::counted(driving, "driving dimension was written as an ordinary one",
                                     "driving dimensions were written as ordinary ones") + ".");
  }
  return rep;
}

}  // namespace

DxfReport exportDxf(const doc::Document& d, const std::string& path, const std::string& version) {
  return noteRules(d, exportWith<dxfRW>(d, path, version));
}

DxfReport exportDwg(const doc::Document& d, const std::string& path, const std::string& version) {
  return noteRules(d, exportWith<dwgRW>(d, path, version));
}

}  // namespace aiocad::io
