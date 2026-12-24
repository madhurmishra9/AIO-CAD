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
#include <optional>
#include <set>
#include <system_error>
#include <type_traits>

#include "document/anchors.h"
#include "document/geometry.h"
#include "document/schema.h"
#include "plan/to_drawing.h"
#include "draw2d/annotate.h"
#include "draw2d/dimension.h"
#include "draw2d/linetypes.h"
#include "draw2d/patterns.h"
#include "draw2d/text.h"
#include "error.h"
#include "io/atomic_file.h"
#include "io/dxf.h"
#include "io/dxf_colours.h"
#include "io/dxf_common.h"
#include "io/dxf_tokens.h"
#include "media/picture.h"
#include "libdwgr.h"
#include "libdxfrw.h"
#include "sheet/to_drawing.h"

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

std::string upper(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

// W is libdxfrw's DXF writer (dxfRW) or its DWG writer (dwgRW). Entities are written by the same
// calls; tables and blocks differ, and kept DXF data (dxf_raw) is written to DXF only.
template <class W>
class Writer final : public DRW_Interface {
 public:
  static constexpr bool kDwg = std::is_same_v<W, dwgRW>;

  struct Sheet {
    const sheet::SheetDrawing* drawing;
    std::string block, name;
    uint32_t layout = 0;
    bool active() const { return block == "*Paper_Space"; }
  };

  Writer(const doc::Document& d, DRW::Version v, const std::string& vname, DxfReport& rep,
         const std::set<EntityId>& exclude, const std::vector<sheet::SheetDrawing>& sheets, const std::filesystem::path* pictures)
      : doc_(d), pictures_(pictures), version_(v), vname_(vname), r12_(v <= DRW::AC1009), rep_(rep) {
    for (const auto& s : sheets) {
      for (const auto& e : s.entities) ents_.emplace(e.id, e);
    }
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
      keptPictures_ = keptPictures_ || (e.type == "dxf_raw" && str(e, "record") == "IMAGEDEF");
      ents_.emplace(e.id, std::move(e));
    }
    const Entity& de = ents_.at(doc::kDocumentEntity);
    units_ = str(de, "units");
    insunits_ = dxf::insunitsOf(units_);
    s_ = 1.0 / dxf::mmPerUnit(insunits_);
    style_ = draw2d::DimStyle::of(&de);
    paperUnit_ = units_ == "in" || units_ == "ft-in" ? 1 / 25.4 : 1;
    std::set<std::string> taken{"STANDARD"};
    for (const auto& [id, e] : ents_) {
      if (e.type != "dim_style") continue;
      const auto capitals = [](std::string n) {
        for (char& c : n) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return n;
      };
      std::string name = e.name;
      for (int i = 2; !taken.insert(capitals(name)).second || capitals(name).starts_with("SHEET "); ++i) {
        name = "Style " + e.name + (i > 2 ? " " + std::to_string(i) : "");
      }
      dimStyles_.emplace(id, name);
    }
    for (const auto& [id, e] : ents_) {
      if (e.type == "layer") layers_.push_back(id);
      if (e.type == "group") {
        ownGroups_.push_back(id);
        for (EntityId m : std::get<doc::Refs>(e.props.at("members"))) memberOf_[m].push_back(id);
      }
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
    placeSheets(sheets);
    findFonts();
  }

  // Which paper space each sheet gets, and what its layout is called.
  void placeSheets(const std::vector<sheet::SheetDrawing>& sheets) {
    if (sheets.empty()) return;
    std::set<std::string> blocks, names{"MODEL"};
    for (const auto& [id, e] : ents_) {
      if (e.type == "block") blocks.insert(upper(e.name));
    }
    // The layouts kept from an imported file: ours join their dictionary.
    if (root_) {
      std::string name;
      for (const auto& g : parsed_.at(root_)) {
        if (g.code == 3) name = g.value;
        if ((g.code != 350 && g.code != 360) || !dxf::iequals(name, "ACAD_LAYOUT")) continue;
        if (auto it = targets_.find(dxf::parseHandle(g.value)); it != targets_.end() && str(ents_.at(it->second), "record") == "DICTIONARY") {
          keptLayouts_ = it->second;
        }
      }
    }
    if (keptLayouts_) {
      for (const auto& g : parsed_.at(keptLayouts_)) {
        if (g.code == 3) names.insert(upper(g.value));
      }
    }
    int n = 0;
    for (const auto& d : sheets) {
      Sheet s{&d, {}, {}};
      if (&d == &sheets.front() && !paperBlock_) {
        s.block = "*Paper_Space";
      } else {
        do {
          s.block = "*Paper_Space" + std::to_string(n++);
        } while (blocks.count(upper(s.block)));
      }
      std::string name = d.name.empty() ? "Sheet" : d.name;
      for (char& c : name) {  // what layout names can't have
        if (std::strchr("<>/\\\":;?*|,=`", c) || static_cast<unsigned char>(c) < 0x20) c = '-';
      }
      if (name.size() > 200) name = dxf::validUtf8(name.substr(0, 200));
      s.name = name;
      for (int k = 2; !names.insert(upper(s.name)).second; ++k) s.name = name + " (" + std::to_string(k) + ")";
      for (const auto& e : d.entities) {
        if (e.type == "dimension") dimSheet_[e.id] = sheets_.size();
      }
      sheets_.push_back(std::move(s));
    }
    if (!r12_) recordCount_["LAYOUT"] += sheets_.size() + (keptLayouts_ ? 0 : 1);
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
  // While it exists, what is written is on a sheet: in millimetres (or inches) of paper, whatever
  // the drawing's units are.
  struct OnPaper {
    OnPaper(Writer& w, const sheet::SheetDrawing& d) : w_(w), s_(w.s_), style_(w.style_) {
      const double drawing = num(w.ents_.at(doc::kDocumentEntity), "ltscale", 1);
      w.blockScale_ = w.paperUnit_ / s_;
      w.lineTypeScale_ = drawing > 0 ? sheet::kPatternScale / drawing * w.blockScale_ : 1;
      w.modelScale_ = s_;
      w.onPaper_ = true;
      w.s_ = w.paperUnit_;
      w.style_ = d.dims;
      w.dimStyle_ = dimStyleName(d);
    }
    ~OnPaper() {
      w_.s_ = s_;
      w_.onPaper_ = false;
      w_.style_ = style_;
      w_.dimStyle_ = "Standard";
      w_.lineTypeScale_ = w_.blockScale_ = 1;
    }
    Writer& w_;
    double s_;
    draw2d::DimStyle style_;
  };
  static std::string dimStyleName(const sheet::SheetDrawing& d) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "Sheet %.4g", d.dims.textHeight);
    return buf;
  }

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
    if (style_.tip == "tick") h.addDouble("$DIMTSZ", style_.arrow * s_ / kTickSize, 40);
    if (style_.rounding > 0) h.addDouble("$DIMRND", style_.rounding * s_, 40);
    if (style_.factor != 1) h.addDouble("$DIMLFAC", style_.factor, 40);
    if (!style_.suffix.empty()) h.addStr("$DIMPOST", "<>" + style_.suffix, 1);
    h.addStr("$DIMTXSTY", textStyleOf(style_.font, style_.suffix), 7);
    // Line types look on paper as they do on the sheet, where the units allow it.
    if (!sheets_.empty() && !r12_) h.addInt("$PSLTSCALE", s_ == paperUnit_ ? 1 : 0, 70);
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
      uint32_t rgb = c ? c->rgba >> 8 : 0xFFFFFF;
      // On sheets, the colour layers start with is drawn black: DXF's colour for that is 7.
      if (!sheets_.empty() && rgb == doc::kLayerColour >> 8) rgb = 0xFFFFFF;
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
    // The outlines of windows are on a layer that is never printed.
    if constexpr (!kDwg) {
      if (!sheets_.empty() && std::none_of(layers_.begin(), layers_.end(), [&](EntityId l) { return dxf::iequals(ents_.at(l).name, kUnprinted); })) {
        DRW_Layer l;
        l.reset();
        l.name = kUnprinted;
        l.color = 7;
        l.lineType = "CONTINUOUS";
        l.plotF = false;
        w->writeLayer(&l);
      }
    }
  }
  static constexpr const char* kUnprinted = "Defpoints";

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
      putTextstyle(ts);
    }
    for (DRW_Textstyle ts : fontStyles_) {
      if (names.insert(upper(ts.name)).second) putTextstyle(ts);
    }
  }
  // A style for each font in use. What our stroke fonts lack, other programs' lack as well.
  void findFonts() {
    std::set<std::string> fonts;
    for (const auto& [id, e] : ents_) {
      if (e.type == "dxf_raw") continue;
      for (const auto& [k, v] : e.props) {
        const auto* s = std::get_if<std::string>(&v);
        if (s && (k == "font" || k == "dim_font")) fonts.insert(*s);
        if (s && !draw2d::inStrokes(*s)) fonts.insert("sans");
        if (const auto* l = std::get_if<doc::Strings>(&v); l && !std::all_of(l->begin(), l->end(), draw2d::inStrokes)) fonts.insert("sans");
      }
    }
    for (const std::string& font : fonts) {
      DRW_Textstyle ts;
      if (font == "simplex") {
        ts.name = "AIO Simplex", ts.font = "simplex.shx";
      } else if (font == "sans-bold") {
        ts.name = "AIO Sans Bold", ts.font = "arialbd.ttf";
      } else if (font == "sans") {
        ts.name = kSans, ts.font = "arial.ttf";
      } else {
        ts.name.clear();
        for (const auto& [id, e] : ents_) {
          if (font.size() == 64 && e.type == "font" && str(e, "media") == font) ts.name = e.name, ts.font = str(e, "file");
        }
        if (ts.name.empty()) continue;
        for (char& c : ts.name) {  // what the names of styles can't have
          if (std::strchr("<>/\\\":;?*|,=`", c) || static_cast<unsigned char>(c) < 0x20) c = '-';
        }
        if (ts.font.empty()) ts.font = ts.name + ".ttf";
      }
      textStyles_[font] = ts.name;
      fontStyles_.push_back(std::move(ts));
    }
  }
  static constexpr const char* kSans = "AIO Sans";
  void putTextstyle(DRW_Textstyle& ts) {
    if constexpr (kDwg) {
      if (w->addTextstyle(&ts)) textStyleHandles_[ts.name] = ts.handle;
    } else {
      w->writeTextstyle(&ts);
    }
  }
  // The same by its handle, which DWG wants.
  uint32_t textStyleHandle(const std::string& name) const {
    const auto it = textStyleHandles_.find(name);
    return it == textStyleHandles_.end() ? 0 : it->second;
  }
  // The style of a text in this font.
  std::string textStyleOf(const std::string& font, const std::string& text) const {
    const auto it = textStyles_.find(font);
    if (it != textStyles_.end()) return it->second;
    return draw2d::inStrokes(text) || !textStyles_.count("sans") ? "Standard" : kSans;
  }
  void writeVports() override {}
  void writeDimstyles() override {
    if constexpr (!kDwg) {
      if (sheets_.empty() && dimStyles_.empty()) return;
      std::set<std::string> written;
      const auto write = [&](const std::string& name) {
        if (!written.insert(name).second) return;
        DRW_Dimstyle d = styleRecord(name, style_);
        w->writeDimstyle(&d);
      };
      write("Standard");
      for (const auto& [id, name] : dimStyles_) {
        DRW_Dimstyle d = styleRecord(name, draw2d::DimStyle::of(nullptr, &ents_.at(id)));
        w->writeDimstyle(&d);
        if (!sheets_.empty() && s_ != paperUnit_) {
          OnPaper on(*this, *sheets_.front().drawing);
          d = styleRecord(name + kOnPaper, draw2d::DimStyle::of(nullptr, &ents_.at(id)));
          w->writeDimstyle(&d);
        }
      }
      for (const Sheet& s : sheets_) {
        OnPaper on(*this, *s.drawing);
        write(dimStyle_);
      }
    } else {
      DRW_Dimstyle standard = styleRecord("Standard", style_);
      w->addDimstyle(&standard);
      for (const auto& [id, name] : dimStyles_) {
        DRW_Dimstyle d = styleRecord(name, draw2d::DimStyle::of(nullptr, &ents_.at(id)));
        if (w->addDimstyle(&d)) styleHandles_[name] = d.handle;
      }
    }
  }
  static constexpr const char* kOnPaper = " (paper)";  // a style's sizes in the units of the paper
  static constexpr double kTickSize = 2.8284271247461903;  // a slanted stroke's length, for its size in DXF
  DRW_Dimstyle styleRecord(const std::string& name, const draw2d::DimStyle& s) const {
    DRW_Dimstyle d;
    d.name = name;
    d.dimtxt = s.textHeight * s_;
    d.dimasz = s.arrow * s_;
    d.dimexo = s.extOffset * s_;
    d.dimexe = s.extBeyond * s_;
    d.dimgap = s.textGap * s_;
    d.dimdec = s.precision;
    d.dimrnd = s.rounding * s_;
    d.dimlfac = s.factor;
    if (!s.suffix.empty()) d.dimpost = "<>" + s.suffix;
    if (s.tip == "tick") d.dimtsz = d.dimasz / kTickSize;
    d.dimtad = 1;
    d.dimtih = d.dimtoh = 0;
    d.dimtxsty = textStyleOf(s.font, s.suffix);
    d.dimtxstyH.ref = textStyleHandle(d.dimtxsty);
    d.dimzin = 8;
    return d;
  }
  // The style a dimension has in the document, and its name in the file.
  draw2d::DimStyle lookOf(const Entity& e) const {
    return draw2d::dimStyleOf(e, style_, [&](EntityId id) {
      const auto it = ents_.find(id);
      return it == ents_.end() ? nullptr : &it->second;
    });
  }
  std::string styleNameOf(const Entity& e) const {
    const auto it = dimStyles_.find(refOf(e, "style"));
    if (it == dimStyles_.end()) return dimStyle_;
    return onPaper_ && modelScale_ != paperUnit_ ? it->second + kOnPaper : it->second;
  }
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
      for (const Sheet& s : sheets_) {
        if (!s.active()) w->writeBlockRecord(s.block);
      }
      for (const auto& [id, name] : dimBlock_) w->writeBlockRecord(name);
    }
  }

  // Starts a block's definition; its entities follow, then closeBlock().
  bool openBlock(const std::string& name, Point base, bool anonymous, bool fields = false) {
    if constexpr (kDwg) {
      const uint32_t h = w->defineBlock(name, coord(base), insunits_);
      return h && w->beginBlockContent(h);
    } else {
      DRW_Block blk;
      blk.name = name;
      blk.basePoint = coord(base);
      if (anonymous) blk.flags = 1;
      if (fields) blk.flags |= 2;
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
      if (!openBlock(e.name, base ? *base : Point{}, anonymous, !fieldsOf(b).empty())) continue;
      owner_ = e.name;
      writeMembers(b);
      owner_.clear();
      closeBlock();
    }
    for (const Sheet& s : sheets_) {
      if (s.active() || !openBlock(s.block, Point{}, false)) continue;
      writeSheet(s);
      closeBlock();
    }
    // Dimension graphics.
    for (const auto& [id, name] : dimBlock_) {
      const Entity& dim = ents_.at(id);
      std::optional<OnPaper> on;
      if (const auto it = dimSheet_.find(id); it != dimSheet_.end()) on.emplace(*this, *sheets_[it->second].drawing);
      if (!openBlock(name, Point{}, true)) continue;
      owner_ = name;
      std::vector<Entity> texts;
      const draw2d::DimStyle look = lookOf(dim);
      const double tol = std::max(look.arrow / 20, 1e-3);
      for (const auto& st : draw2d::dimensionMarks(dim, look, tol, &texts).strokes) {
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
    for (const Sheet& s : sheets_) {
      if (s.active()) writeSheet(s);
    }
    if constexpr (kDwg) {
      return;
    } else {
      writeGroupsAndRoot();
    }
  }

  // A sheet: the paper itself, windows onto the drawing, and what is on it.
  void writeSheet(const Sheet& s) {
    const double model = s_;
    OnPaper on(*this, *s.drawing);
    paper_ = true;
    if constexpr (!kDwg) {
      const geom2d::Vec2 size = s.drawing->size;
      int n = 1;
      const auto window = [&](const geom2d::Box2& at, geom2d::Vec2 centre, double height, const std::vector<EntityId>& hidden) {
        DRW_Viewport v;
        Common c;
        c.layer = kUnprinted;
        c.lineType = "BYLAYER";
        copyCommon(c, v);
        v.basePoint = coord(Point{at.centre().x, at.centre().y});
        v.pswidth = (at.max.x - at.min.x) * s_;
        v.psheight = (at.max.y - at.min.y) * s_;
        v.vpID = v.vpstatus = n++;
        v.centerPX = centre.x;
        v.centerPY = centre.y;
        v.viewHeight = height;
        v.statusFlags = 0x8000 | 0x4000;  // on, and its scale is locked
        for (EntityId l : hidden) {
          if (auto it = layerHandle_.find(l); it != layerHandle_.end()) v.frozenLayerHandles.push_back(it->second);
        }
        return w->writeViewport(&v) ? v.handle : 0;
      };
      // The first one is the paper.
      paperView_[&s] = window({{0, 0}, size}, size * (s_ / 2), size.y * s_, {});
      for (const auto& v : s.drawing->windows) {
        const double height = (v.paper.max.y - v.paper.min.y) * v.scale;
        if (!(height > 0 && v.paper.max.x > v.paper.min.x)) continue;
        window(v.paper, v.centre * model, height * model, v.hidden);
      }
    }
    writeMembers(s.drawing->sheet);
    paper_ = false;
  }

  // The document's groups, of what was written.
  std::vector<DRW_Group> ownGroups() {
    std::vector<DRW_Group> out;
    std::set<std::string> names;
    int n = 0;
    for (EntityId id : ownGroups_) {
      const Entity& e = ents_.at(id);
      DRW_Group g;
      for (EntityId m : std::get<doc::Refs>(e.props.at("members"))) {
        if (const auto it = emitted_.find(m); it != emitted_.end()) g.m_entityHandles.push_back(it->second);
      }
      if (g.m_entityHandles.size() < 2) continue;
      std::string key = e.name;
      for (char& c : key) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      g.m_isUnnamed = e.name.empty() || e.name[0] == '*' || !names.insert(key).second;
      g.name = g.m_isUnnamed ? "*A" + std::to_string(++n + groups_.size()) : e.name;
      if constexpr (!kDwg) g.handle = groupHandle(id);
      out.push_back(std::move(g));
    }
    return out;
  }

  void writeGroupsAndRoot() {
    if (r12_ && !ownGroups_.empty()) rep_.leftOut["group"] += ownGroups_.size();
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
    for (DRW_Group& g : ownGroups()) {
      if (std::any_of(groups.begin(), groups.end(), [&](const auto& x) { return dxf::iequals(x.name, g.name); })) {
        g.name = "*A" + std::to_string(groups.size() + 1), g.m_isUnnamed = true;
      }
      for (uint32_t h : g.m_entityHandles) w->bindSourceEntityHandle(h, h);
      groups.push_back(std::move(g));
    }
    w->setGroups(groups);
    std::vector<std::pair<std::string, std::string>> entries;
    if (root_) {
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
    }
    if (!sheets_.empty()) {
      for (Sheet& s : sheets_) s.layout = w->allocHandle();
      if (!keptLayouts_) {
        layouts_ = w->allocHandle();
        modelLayout_ = w->allocHandle();
        std::erase_if(entries, [](const auto& e) { return dxf::iequals(e.first, "ACAD_LAYOUT"); });
        entries.emplace_back("ACAD_LAYOUT", dxf::hexHandle(layouts_));
      }
    }
    if (root_ || !entries.empty()) w->setRootDictEntries(entries);
  }

  // The layouts' records by the block each is of, in capitals: what a block record refers to.
  std::map<std::string, std::string> layoutOfBlock() const {
    std::map<std::string, std::string> out;
    for (const auto& [h, id] : targets_) {
      const auto written = out_.find(id);
      if (str(ents_.at(id), "record") != "LAYOUT" || written == out_.end()) continue;
      for (const auto& g : parsed_.at(id)) {
        if (g.code != 330) continue;
        if (g.value == dxf::kRefModelSpace) out["*MODEL_SPACE"] = dxf::hexHandle(written->second);
        if (const auto b = ents_.find(dxf::entityOfRef(g.value)); b != ents_.end()) out[upper(b->second.name)] = dxf::hexHandle(written->second);
      }
    }
    for (const Sheet& s : sheets_) {
      if (s.layout) out[upper(s.block)] = dxf::hexHandle(s.layout);
    }
    if (modelLayout_) out["*MODEL_SPACE"] = dxf::hexHandle(modelLayout_);
    return out;
  }

  using Groups = std::vector<std::pair<int, std::string>>;
  void writeRecord(const char* name, const Groups& groups) {
    DRW_RawDxfObject obj;
    obj.name = name;
    obj.m_version = DRW::UNKNOWNV;
    obj.hasRawValues = true;
    for (const auto& [code, value] : groups) {
      obj.groups.emplace_back(code, value);
      obj.rawValues.push_back(value);
    }
    w->writeRawDxfObject(&obj);
  }

  // A layout, of a sheet or (null) of model space.
  void writeLayout(const Sheet* s, int tab) {
    const auto n = [](double v) {
      char buf[40];
      std::snprintf(buf, sizeof buf, "%.16g", v);
      return std::string(buf);
    };
    const geom2d::Vec2 size = s ? s->drawing->size : geom2d::Vec2{};
    std::string paper;
    if (s) {
      char buf[128];
      const bool iso = !s->drawing->paper.empty() && s->drawing->paper[0] == 'A' && s->drawing->paper.size() == 2;
      std::snprintf(buf, sizeof buf, "%s%s_(%.2f_x_%.2f_%s)", iso ? "ISO_" : "", s->drawing->paper.c_str(), size.x / (iso ? 1 : 25.4),
                    size.y / (iso ? 1 : 25.4), iso ? "MM" : "Inches");
      paper = buf;
    }
    const std::string dictionary = dxf::hexHandle(keptLayouts_ ? out_.at(keptLayouts_) : layouts_);
    const bool inches = paperUnit_ != 1;
    // Page setup: the whole paper at 1:1. Plot lineweights and styles; the drawing below the paper.
    Groups g{{5, dxf::hexHandle(s ? s->layout : modelLayout_)}, {330, dictionary}, {100, "AcDbPlotSettings"}, {1, ""},
             {2, "none_device"}, {4, paper}, {6, ""}, {40, "0"}, {41, "0"}, {42, "0"}, {43, "0"}, {44, n(size.x)}, {45, n(size.y)},
             {46, "0"}, {47, "0"}, {48, "0"}, {49, "0"}, {140, "0"}, {141, "0"}, {142, "1"}, {143, "1"},
             {70, s ? "688" : "1712"}, {72, inches ? "0" : "1"}, {73, "0"}, {74, s ? "5" : "0"}, {7, ""}, {75, "16"}};
    if (version_ > DRW::AC1015) g.insert(g.end(), {{76, "0"}, {77, "2"}, {78, "300"}});
    g.insert(g.end(), {{147, "1"}, {148, "0"}, {149, "0"}});
    const std::string wide = n(size.x * paperUnit_), high = n(size.y * paperUnit_);
    const std::string block =
        !s ? dxf::hexHandle(DRW::DxfModelSpaceBlockRecordHandle)
           : dxf::hexHandle(s->active() ? DRW::DxfPaperSpaceBlockRecordHandle : w->getBlockRecordHandleToWrite(s->block));
    g.insert(g.end(), {{100, "AcDbLayout"}, {1, s ? s->name : "Model"}, {70, "1"}, {71, std::to_string(tab)}, {10, "0"}, {20, "0"},
                       {11, wide}, {21, high}, {12, "0"}, {22, "0"}, {32, "0"}, {14, "0"}, {24, "0"}, {34, "0"}, {15, wide},
                       {25, high}, {35, "0"}, {146, "0"}, {13, "0"}, {23, "0"}, {33, "0"}, {16, "1"}, {26, "0"}, {36, "0"},
                       {17, "0"}, {27, "1"}, {37, "0"}, {76, "0"}, {330, block}});
    if (const auto v = paperView_.find(s); v != paperView_.end() && v->second) g.push_back({331, dxf::hexHandle(v->second)});
    writeRecord("LAYOUT", g);
  }

  // The dictionary of layouts, or what is added to the kept one.
  Groups layoutEntries() const {
    Groups out;
    for (const Sheet& s : sheets_) {
      out.push_back({3, s.name});
      out.push_back({350, dxf::hexHandle(s.layout)});
    }
    return out;
  }

  void writeObjects() override {
    if constexpr (!kDwg) {
      for (EntityId id : objects_) replay(ents_.at(id));
      if (r12_ || sheets_.empty()) return;
      int tab = 1;
      if (keptLayouts_) {
        handleFor(keptLayouts_);
        for (const auto& [h, id] : targets_) tab += str(ents_.at(id), "record") == "LAYOUT";
      } else {
        Groups g{{5, dxf::hexHandle(layouts_)}, {330, "C"}, {100, "AcDbDictionary"}, {281, "1"}, {3, "Model"}, {350, dxf::hexHandle(modelLayout_)}};
        for (auto& e : layoutEntries()) g.push_back(std::move(e));
        writeRecord("DICTIONARY", g);
        writeLayout(nullptr, 0);
      }
      for (const Sheet& s : sheets_) writeLayout(&s, tab++);
    } else if (!ownGroups_.empty()) {
      rep_.leftOut["group"] += ownGroups_.size();  // libdxfrw writes them without the list that names them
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

  size_t pictures() const { return saved_.size(); }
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
    e.ltypeScale = lineTypeScale_;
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
    if (t == "field") return writeField(e, c);
    if (t == "insert") {
      auto b = ents_.find(refOf(e, "block"));
      if (b == ents_.end()) return false;
      DRW_Insert in;
      copyCommon(c, in);
      in.name = b->second.name;
      in.basePoint = coord(*prop<Point>(e, "position"));
      in.xscale = num(e, "scale_x", 1) * blockScale_;
      in.yscale = num(e, "scale_y", 1) * blockScale_;
      in.zscale = 1;
      in.ltypeScale = 1;
      in.angle = num(e, "rotation") * kDegToRad;
      return writeFields(e, b->second, c, in) && noted(w->writeInsert(&in), in);
    }
    if (t == "image") return writePicture(e, c);
    if (t == "dimension") return writeDimension(e, c);
    if (t == "hatch" && !r12_) return writeHatch(e, c);  // R12 has no HATCH
    return false;
  }

  bool writePicture(const Entity& e, const Common& c) {
    if constexpr (kDwg) {
      return false;
    } else {
      const auto p = doc_.picture(str(e, "media"));
      // Pictures kept from an imported file have the one dictionary there can be.
      if (!pictures_ || !p || r12_ || keptPictures_) return false;
      const std::string file = "picture-" + p->id.substr(0, 16) + (p->jpeg ? ".jpg" : ".png");
      if (!saved_.count(file)) {
        try {
          const std::u8string to = (*pictures_ / dxf::pathOf(file)).u8string();
          writeFileAtomically({to.begin(), to.end()}, p->bytes);
        } catch (const Error&) {
          return false;
        }
        saved_.insert(file);
      }
      // Other programs show a photo as it is stored, so it is placed turned.
      const doc::Point at = *prop<Point>(e, "position");
      const double turn = num(e, "rotation") * kDegToRad, width = num(e, "width"), height = num(e, "height");
      const auto place = [&](double x, double y) {
        const media::Spot s = media::seenAt(p->turn, {x, y});
        const double u = s.x * width, v = (1 - s.y) * height;
        return Point{at.x + u * std::cos(turn) - v * std::sin(turn), at.y + u * std::sin(turn) + v * std::cos(turn)};
      };
      const bool swapped = p->turn >= 5;
      const double across = swapped ? p->height : p->width, down = swapped ? p->width : p->height;
      const Point o = place(0, 1), u = place(1, 1), v = place(0, 0);
      DRW_Image i;
      copyCommon(c, i);
      i.basePoint = coord(o);
      i.secPoint = DRW_Coord((u.x - o.x) * s_ / across, (u.y - o.y) * s_ / across, 0);
      i.vVector = DRW_Coord((v.x - o.x) * s_ / down, (v.y - o.y) * s_ / down, 0);
      i.sizeu = across;
      i.sizev = down;
      i.m_displayProps = 1 | 2 | 8;  // shown, turned too, and transparent where it is
      i.fade = int(std::lround(100 * (1 - num(e, "opacity", 1))));
      DRW_ImageDef* def = w->writeImage(&i, file);
      if (!def) return false;
      def->u = across;
      def->v = down;
      def->up = 1 / across;
      def->vp = 1 / down;
      def->loaded = 1;
      def->resolution = 0;
      return noted(true, i);
    }
  }

  // ---- fields: attributes of blocks
  std::vector<const Entity*> fieldsOf(EntityId block) const {
    std::vector<const Entity*> out;
    if (const auto it = members_.find(block); it != members_.end()) {
      for (EntityId id : it->second) {
        if (const Entity& e = ents_.at(id); e.type == "field") out.push_back(&e);
      }
    }
    return out;
  }

  // How narrow letters must be for a text to fit into `width`.
  static double fitted(const std::string& text, double height, const std::string& font, double width) {
    const double is = width > 0 ? draw2d::textWidth(text, height, font) : 0;
    return is > width ? width / is : 1;
  }

  template <class A>
  void fillField(A& a, const Entity& f, const std::string& text) const {
    a.text = text;
    std::replace(a.text.begin(), a.text.end(), '\n', ' ');
    a.tag = str(f, "tag");
    std::replace(a.tag.begin(), a.tag.end(), ' ', '_');  // tags are one word
    a.style = textStyleOf(str(f, "font"), text);
    a.styleH.ref = textStyleHandle(a.style);
    a.widthscale = fitted(text, num(f, "height"), str(f, "font"), num(f, "width"));
    align(a, str(f, "halign"), str(f, "valign"));
  }

  static void align(DRW_Text& t, const std::string& ha, const std::string& va) {
    t.alignH = ha == "center" ? DRW_Text::HCenter : ha == "right" ? DRW_Text::HRight : DRW_Text::HLeft;
    t.alignV = va == "bottom" ? DRW_Text::VBottom
               : va == "middle" ? DRW_Text::VMiddle
               : va == "top"    ? DRW_Text::VTop
                                : DRW_Text::VBaseLine;
  }

  // In a block: an attribute's definition. Elsewhere: the text it shows.
  bool writeField(const Entity& e, const Common& c) {
    const auto owner = ents_.find(refOf(e, "owner"));
    if (owner != ents_.end() && owner->second.type == "block") {
      if constexpr (kDwg) {
        return true;  // each insert has its texts
      } else {
        DRW_Attdef a;
        copyCommon(c, a);
        fillField(a, e, str(e, "text"));
        a.prompt = str(e, "prompt");
        std::replace(a.prompt.begin(), a.prompt.end(), '\n', ' ');
        a.height = num(e, "height") * s_;
        a.angle = num(e, "rotation");
        a.basePoint = a.secPoint = coord(*prop<Point>(e, "position"));
        return noted(w->writeAttdef(&a), a);
      }
    }
    Entity t = e;
    t.type = "text";
    t.props["fit_width"] = num(e, "width");
    return str(e, "text").empty() || writeText(t, c);
  }

  // What an insert's fields say, where the block has them.
  bool writeFields(const Entity& insert, const Entity& block, const Common& c, DRW_Insert& in) {
    const std::vector<const Entity*> fields = fieldsOf(block.id);
    if (fields.empty()) return true;
    const Point* base = prop<Point>(block, "base");
    const double sx = num(insert, "scale_x", 1), sy = num(insert, "scale_y", 1);
    const geom2d::Affine m = geom2d::Affine::translate(base ? -doc::vec(*base) : geom2d::Vec2{})
                                 .then(geom2d::Affine::scale(sx, sy))
                                 .then(geom2d::Affine::rotate(num(insert, "rotation") * kDegToRad))
                                 .then(geom2d::Affine::translate(doc::vec(*prop<Point>(insert, "position"))));
    bool ok = true;
    for (const Entity* f : fields) {
      const std::string text = draw2d::fieldText(*f, prop<doc::Strings>(insert, "fields"), nullptr);
      const geom2d::Vec2 along = m.applyVector(geom2d::polar(num(*f, "rotation") * kDegToRad));
      const geom2d::Vec2 up = m.applyVector(geom2d::perp(geom2d::polar(num(*f, "rotation") * kDegToRad)));
      const geom2d::Vec2 at = m.apply(doc::vec(*prop<Point>(*f, "position")));
      const double height = num(*f, "height") * geom2d::norm(up), angle = geom2d::angleOf(along) / kDegToRad;
      const double wide = geom2d::norm(up) > 0 ? geom2d::norm(along) / geom2d::norm(up) : 1;
      Common own = commonOf(*f);
      if (own.layer == "0") own.layer = c.layer;
      if constexpr (kDwg) {
        if (text.empty()) continue;
        Entity t = *f;
        t.props["text"] = text;
        t.props["position"] = doc::pointOf(at);
        t.props["height"] = height;
        t.props["rotation"] = angle;
        t.props["fit_width"] = num(*f, "width") * geom2d::norm(along);
        ok = writeText(t, own) && ok;
        lastHandle_ = 0;
      } else {
        auto a = std::make_shared<DRW_Attrib>();
        copyCommon(own, *a);
        fillField(*a, *f, text);
        a->widthscale *= wide;
        a->height = height * s_;
        a->angle = angle;
        a->basePoint = a->secPoint = coord(doc::pointOf(at));
        in.attlist.push_back(std::move(a));
      }
    }
    return ok;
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
      m.style = textStyleOf(str(e, "font"), text);
      m.styleH.ref = textStyleHandle(m.style);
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
        t.style = textStyleOf(str(e, "font"), part);
        t.styleH.ref = textStyleHandle(t.style);
        const double down = line * h * 1.666 / s_;  // AutoCAD's default line spacing
        const Point p{pos.x + std::sin(rot * kDegToRad) * down, pos.y - std::cos(rot * kDegToRad) * down};
        t.basePoint = t.secPoint = coord(p);
        t.widthscale = fitted(part, num(e, "height"), str(e, "font"), num(e, "fit_width"));
        align(t, ha, va);
        ok = noted(w->writeText(&t), t) && ok;
      }
      ++line;
      start = end + 1;
    }
    return ok;
  }

  // DWG refers to a dimension's style by handle, which libdxfrw leaves to the class itself.
  template <class D>
  struct Styled : D {
    void refer(uint32_t style) { this->dimStyleH.ref = style; }
  };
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
    draw2d::dimensionMarks(e, lookOf(e), 1.0, &texts);
    const Point tp = texts.empty() ? Point{p.back().x, p.back().y} : *prop<Point>(texts.front(), "position");
    std::string text = str(e, "text");
    // Group 70: the kind, and 32: the block is this dimension's alone.
    auto fillCommon = [&](auto& d, int type) {
      copyCommon(c, d);
      d.type = type | 32;
      d.setName(dimBlock_.at(e.id));
      d.setStyle(styleNameOf(e));
      if (const auto it = styleHandles_.find(styleNameOf(e)); it != styleHandles_.end()) d.refer(it->second);
      d.setText(text);
      d.setTextPoint(coord(tp));
    };
    if (kind == "linear" || kind == "aligned") {
      if (p.size() < 3) return false;
      if (kind == "linear") {
        Styled<DRW_DimLinear> d;
        fillCommon(d, 0);
        d.setDef1Point(coord(p[0]));
        d.setDef2Point(coord(p[1]));
        d.setDefPoint(coord(dimLinePoint(e)));
        d.setAngle(num(e, "rotation"));
        return noted(w->writeDimension(&d), d);
      }
      Styled<DRW_DimAligned> d;
      fillCommon(d, 1);
      d.setDef1Point(coord(p[0]));
      d.setDef2Point(coord(p[1]));
      d.setDefPoint(coord(dimLinePoint(e)));
      return noted(w->writeDimension(&d), d);
    }
    if (kind == "radial") {
      Styled<DRW_DimRadial> d;
      fillCommon(d, 4);
      d.setCenterPoint(coord(p[0]));
      d.setDiameterPoint(coord(p[1]));
      return noted(w->writeDimension(&d), d);
    }
    if (kind == "diameter") {
      Styled<DRW_DimDiametric> d;
      fillCommon(d, 3);
      d.setDiameter2Point(coord(p[0]));
      d.setDiameter1Point(coord(p[1]));
      return noted(w->writeDimension(&d), d);
    }
    if (kind == "angular" && p.size() >= 4) {
      // The two-line form (type 2), both lines from the vertex: more readers draw it than the
      // three-point form (LibreCAD 2.2 draws no three-point angular dimensions).
      Styled<DRW_DimAngular> d;
      fillCommon(d, 2);
      d.setFirstLine1(coord(p[0]));
      d.setFirstLine2(coord(p[1]));
      d.setSecondLine1(coord(p[0]));
      d.setSecondLine2(coord(p[2]));
      d.setDimPoint(coord(p[3]));
      return noted(w->writeDimension(&d), d);
    }
    if (kind == "ordinate" && p.size() >= 3) {
      // Its text says the distance from the origin, whichever way that is measured.
      Styled<DRW_DimOrdinate> d;
      const bool across = std::fabs(std::cos(num(e, "rotation") * kDegToRad)) > 0.5;
      fillCommon(d, across ? 6 | 64 : 6);
      d.setOriginPoint(coord(p[0]));
      d.setFirstLine(coord(p[1]));
      d.setSecondLine(coord(p[2]));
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
      if (e.id == keptLayouts_) {
        for (const auto& [code, value] : layoutEntries()) gs.push_back({code, value});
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

  const doc::Document& doc_;
  const std::filesystem::path* pictures_;  // the folder they go to, or null
  std::set<std::string> saved_;            // of them
  bool keptPictures_ = false;              // an imported file's
  std::map<EntityId, Entity> ents_;
  DRW::Version version_;
  std::string vname_;
  bool r12_;
  DxfReport& rep_;
  std::string units_;
  int insunits_ = 4;
  double s_ = 1;  // units per mm where it is being written: the drawing's, or the paper's
  double paperUnit_ = 1, blockScale_ = 1, lineTypeScale_ = 1;
  std::string dimStyle_ = "Standard";
  std::map<EntityId, std::string> dimStyles_;  // the document's, with their names in the file
  std::map<std::string, uint32_t> styleHandles_;  // DWG
  bool onPaper_ = false;
  double modelScale_ = 1;
  std::vector<Sheet> sheets_;
  std::map<EntityId, size_t> dimSheet_;  // dimensions on sheets
  std::map<const Sheet*, uint32_t> paperView_;
  EntityId keptLayouts_ = doc::kNoEntity;  // an imported file's dictionary of layouts
  uint32_t layouts_ = 0, modelLayout_ = 0;  // else ours, and model space's layout
  draw2d::DimStyle style_;
  std::vector<DRW_Textstyle> fontStyles_;
  std::map<std::string, std::string> textStyles_;  // font -> the style that names it
  std::map<std::string, uint32_t> textStyleHandles_;  // in DWG
  std::vector<EntityId> layers_, blocks_, customTypes_, styles_, classes_, groups_, objects_;
  EntityId root_ = doc::kNoEntity, paperBlock_ = doc::kNoEntity;
  std::map<EntityId, std::vector<dxf::Group>> parsed_;  // kept records' data
  std::map<uint32_t, EntityId> targets_;   // kept records written, by their original handle
  std::map<std::string, size_t> recordCount_;  // ... by record type
  std::map<uint32_t, EntityId> groupSources_;  // kept groups, by original handle
  std::vector<EntityId> ownGroups_;          // the document's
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

// Each block record of a layout names it (group 340), which libdxfrw doesn't write.
void linkLayouts(std::vector<uint8_t>& bytes, const std::map<std::string, std::string>& layouts) {
  if (layouts.empty()) return;
  const std::string_view dxf(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  const std::string_view mark = "AcDbBlockTableRecord";
  const size_t end = std::min(dxf.find("\nBLOCKS"), dxf.size());
  const std::string eol = dxf.find("\r\n") < end ? "\r\n" : "\n";
  std::string out;
  size_t from = 0;
  for (size_t at = dxf.find(mark); at < end; at = dxf.find(mark, at + 1)) {
    const size_t code = dxf.find('\n', at), name = dxf.find('\n', code + 1), next = dxf.find('\n', name + 1);
    if (next == std::string::npos) break;
    if (dxf::trimmed(dxf.substr(code + 1, name - code - 1)) != "2") continue;
    const auto it = layouts.find(upper(dxf::trimmed(dxf.substr(name + 1, next - name - 1))));
    if (it == layouts.end()) continue;
    out.append(dxf, from, next + 1 - from);
    out += "340" + eol + it->second + eol;
    from = next + 1;
  }
  out.append(dxf, from);
  bytes.assign(out.begin(), out.end());
}

// Writes with libdxfrw's DXF writer (dxfRW) or DWG writer (dwgRW).
template <class W>
DxfReport exportWith(const doc::Document& d, const std::string& path, const std::string& version,
                     const std::vector<sheet::SheetDrawing>& sheets, bool pictures) {
  constexpr bool kDwg = std::is_same_v<W, dwgRW>;
  const char* kind = kDwg ? "DWG" : "DXF";
  const DRW::Version v = kDwg ? dwgVersionOf(version) : versionOf(version);
  // A plan is written as its drawing (Plan to Draft): other programs see lines, hatches, text...
  if (std::vector<doc::Entity> all = d.snapshot(); plan::hasPlanObjects(all)) {
    const plan::DrawingExport x = plan::asDrawing(std::move(all), d.nextId());
    std::vector<sheet::SheetDrawing> moved = sheets;  // their windows follow the floors they show
    for (auto& s : moved) {
      for (auto& w : s.windows) {
        const auto v = d.get(w.view);
        const auto f = v ? x.floors.find(std::get<doc::Ref>(v->props.at("floor")).id) : x.floors.end();
        if (f != x.floors.end()) w.centre = w.centre + f->second;
      }
    }
    x.document->takePictures(d);
    DxfReport rep = exportWith<W>(*x.document, path, version, moved, pictures);
    if (!x.floors.empty()) {
      rep.notes.insert(rep.notes.begin(), dxf::counted(x.floors.size(), "floor above or below the ground floor was", "floors above or below the ground floor were") +
                                              " written as a block beside it.");
    }
    rep.notes.insert(rep.notes.begin(),
                     dxf::counted(x.planObjects, "plan object was", "plan objects were") + " written as " +
                         dxf::counted(x.entities, "drawing entity", "drawing entities") +
                         " (lines, arcs, hatches, text and dimensions) on the A-WALL, A-DOOR, A-GLAZ... layers.");
    return rep;
  }

  // libdxfrw opens a narrow path, which Windows reads in the ANSI code page. So write a temporary
  // file in a folder whose path is ASCII, then publish its bytes to the UTF-8 path atomically.
  std::filesystem::path dir = dxf::pathOf(path).parent_path();
  if (dir.empty()) dir = ".";
  const std::filesystem::path folder = dir;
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
    Writer<W> wr(d, v, version, rep, exclude, sheets, pictures ? &folder : nullptr);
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
    std::vector<uint8_t> bytes = readFile(std::string(tmp8.begin(), tmp8.end()), kMaxDxfBytes * 2);
    if constexpr (!kDwg) linkLayouts(bytes, wr.layoutOfBlock());
    writeFileAtomically(path, bytes);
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
    if (wr.pictures()) {
      rep.notes.push_back(dxf::counted(wr.pictures(), "picture is a file of its own", "pictures are files of their own") +
                          " beside the DXF file: keep them together.");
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
  const auto find = [&](EntityId id) { return d.get(id); };
  // Sketches aren't written at all, so neither is anything on them.
  const auto sketched = [&](const std::optional<Entity>& e) {
    const auto space = e ? find(doc::spaceOf(*e)) : std::nullopt;
    return space && space->type == "sketch";
  };
  for (const auto& e : d.snapshot()) {
    if (e.type == "constraint") {
      const auto& on = std::get<doc::Anchors>(e.props.at("anchors"));
      rules += on.empty() || !sketched(find(on.front().id));
    }
    driving += e.type == "dimension" && flag(e, "driving") && !sketched(e);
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

namespace {

bool isSheet(const Entity& e) { return e.type == "sheet"; }

template <class W>
DxfReport exportAll(const doc::Document& d, const std::string& path, const std::string& version, const SheetExport& with) {
  std::vector<Entity> all = d.snapshot();
  const size_t count = std::count_if(all.begin(), all.end(), isSheet);
  if (!count) {
    DxfReport rep = noteRules(d, exportWith<W>(d, path, version, {}, with.pictures));
    if (std::any_of(all.begin(), all.end(), [](const Entity& e) { return e.type == "body"; })) {
      rep.notes.push_back("Parts aren't written: put their views on a sheet, or export them as STEP or STL.");
    }
    return rep;
  }

  constexpr bool kDwg = std::is_same_v<W, dwgRW>;
  std::vector<sheet::SheetDrawing> sheets;
  EntityId nextId = d.nextId();
  std::set<EntityId> ids;
  {
    draw2d::Scene scene;
    for (const auto& e : all) {
      if (isSheet(e)) ids.insert(e.id);
      scene.put(e);
    }
    if (!kDwg && version != "AC1009") {
      sheet::Options opt;
      opt.tolerance = 0.005;
      opt.parts = with.parts;
      opt.texts["document"] = with.title;
      sheets = sheet::asDrawings(scene, opt, nextId);
    }
  }
  // The drawing without them.
  std::erase_if(all, [&](const Entity& e) { return ids.count(e.id) || ids.count(refOf(e, "owner")); });
  const auto rest = doc::Document::fromEntities(std::move(all), nextId);
  rest->takePictures(d);
  DxfReport rep = noteRules(*rest, exportWith<W>(*rest, path, version, sheets, with.pictures));
  if (sheets.empty()) {
    rep.leftOut["sheet"] += count;
    rep.notes.push_back(dxf::counted(count, "sheet wasn't", "sheets weren't") + " written: " +
                        (kDwg ? "export as DXF" : "export as DXF R2000 or later") + " to get " + (count == 1 ? "it" : "them") +
                        " as a layout, or as PDF.");
  } else {
    rep.notes.push_back(dxf::counted(count, "sheet was written as a layout", "sheets were written as layouts") +
                        ": views of a part are plain lines there, and its dimensions are texts that say the true size.");
  }
  return rep;
}

}  // namespace

DxfReport exportDxf(const doc::Document& d, const std::string& path, const std::string& version, const SheetExport& sheets) {
  return exportAll<dxfRW>(d, path, version, sheets);
}

DxfReport exportDwg(const doc::Document& d, const std::string& path, const std::string& version) {
  return exportAll<dwgRW>(d, path, version, {});
}

}  // namespace aiocad::io
