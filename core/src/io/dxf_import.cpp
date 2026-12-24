// SPDX-License-Identifier: GPL-3.0-or-later
// DXF import (ADR-016). libdxfrw reads the file and calls back with what it models; a token
// pre-pass over the same bytes keeps everything else verbatim as dxf_raw entities.
#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <unordered_map>

#include "document/geometry.h"
#include "document/schema.h"
#include "error.h"
#include "geom2d/edit.h"
#include "io/atomic_file.h"
#include "io/dxf.h"
#include "io/dxf_colours.h"
#include "io/dxf_common.h"
#include "io/dxf_tokens.h"
#include "media/picture.h"
#include "libdwgr.h"
#include "libdxfrw.h"

namespace aiocad::io {

using doc::Entity;
using doc::EntityId;
using doc::Point;
using doc::Points;
using doc::Ref;
using doc::Value;

namespace {

std::string upper(std::string s) {
  for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

constexpr double kRadToDeg = 180.0 / geom2d::kPi;

Entity blank(const std::string& type) {
  const doc::TypeSpec* t = doc::findType(type);
  Entity e;
  e.type = type;
  for (const auto& p : t->props) e.props.emplace(p.name, p.def);
  return e;
}

// ------------------------------------------------------------------ text

void appendUtf8(std::string& out, uint32_t cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = '?';
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

bool hex4(std::string_view s, size_t i, uint32_t& cp) {
  if (i + 4 > s.size()) return false;
  cp = 0;
  for (size_t k = 0; k < 4; ++k) {
    const char c = s[i + k];
    cp <<= 4;
    if (c >= '0' && c <= '9') {
      cp |= static_cast<uint32_t>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      cp |= static_cast<uint32_t>(c - 'a' + 10);
    } else if (c >= 'A' && c <= 'F') {
      cp |= static_cast<uint32_t>(c - 'A' + 10);
    } else {
      return false;
    }
  }
  return true;
}

// TEXT control codes: %%c %%d %%p, %%nnn, %%u/%%o (underline/overline toggles: dropped).
std::string plainText(std::string_view s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 2 < s.size() && (s[i + 1] == 'U' || s[i + 1] == 'u') && s[i + 2] == '+') {
      uint32_t cp;
      if (hex4(s, i + 3, cp)) {
        appendUtf8(out, cp);
        i += 6;
        continue;
      }
    }
    if (s[i] != '%' || i + 2 >= s.size() || s[i + 1] != '%') {
      out.push_back(s[i]);
      continue;
    }
    const char c = s[i + 2];
    switch (c) {
      case 'c': case 'C': appendUtf8(out, 0x2300); i += 2; break;  // diameter sign
      case 'd': case 'D': appendUtf8(out, 0xB0); i += 2; break;    // degree sign
      case 'p': case 'P': appendUtf8(out, 0xB1); i += 2; break;    // plus-minus
      case '%': out.push_back('%'); i += 2; break;
      case 'u': case 'U': case 'o': case 'O': case 'k': case 'K': i += 2; break;
      default:
        if (c >= '0' && c <= '9' && i + 4 < s.size()) {
          const int code = (s[i + 2] - '0') * 100 + (s[i + 3] - '0') * 10 + (s[i + 4] - '0');
          if (s[i + 3] >= '0' && s[i + 3] <= '9' && s[i + 4] >= '0' && s[i + 4] <= '9' && code > 0 && code < 256) {
            appendUtf8(out, static_cast<uint32_t>(code));
            i += 4;
            break;
          }
        }
        out.push_back('%');
    }
  }
  return out;
}

// MTEXT: \P new paragraph, \~ non-breaking space, \S a^b; stacked text, {...} groups, and
// formatting codes (\fArial|b0;, \H2.5x;, \C1; ...), which are dropped.
std::string plainMText(std::string_view s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '{' || c == '}') continue;
    if (c != '\\' || i + 1 >= s.size()) {
      out.push_back(c);
      continue;
    }
    const char d = s[i + 1];
    switch (d) {
      case 'P': case 'X': out.push_back('\n'); ++i; break;
      case '~': out.push_back(' '); ++i; break;
      case '\\': case '{': case '}': out.push_back(d); ++i; break;
      case 'U': case 'u': {
        uint32_t cp;
        if (i + 2 < s.size() && s[i + 2] == '+' && hex4(s, i + 3, cp)) {
          appendUtf8(out, cp);
          i += 6;
        } else {
          ++i;
        }
        break;
      }
      case 'S': {
        const size_t e = s.find(';', i + 2);
        const size_t stop = e == std::string_view::npos ? s.size() : e;
        for (size_t k = i + 2; k < stop; ++k) {
          const char x = s[k];
          out.push_back(x == '^' || x == '#' ? '/' : x);
        }
        i = stop;
        break;
      }
      case 'f': case 'F': case 'H': case 'h': case 'W': case 'w': case 'Q': case 'q': case 'T': case 't':
      case 'A': case 'a': case 'C': case 'c': case 'p': {
        const size_t e = s.find(';', i + 2);
        i = e == std::string_view::npos ? s.size() : e;
        break;
      }
      case 'L': case 'l': case 'O': case 'o': case 'K': case 'k': case 'N': ++i; break;
      default: ++i; out.push_back(d);
    }
  }
  return out;
}

// ------------------------------------------------------------------ records

// Unmodelled records that can't be written back: ACIS solids and surfaces keep their data inline
// (groups 1 and 3) before R2013 only; later ones keep it in an ACDSDATA section AIO-CAD doesn't
// keep.
bool needsUnkeptData(const dxf::Record& r) {
  static const std::set<std::string, std::less<>> kAcis{"3DSOLID",         "REGION",          "BODY",
                                                        "SURFACE",         "EXTRUDEDSURFACE", "LOFTEDSURFACE",
                                                        "REVOLVEDSURFACE", "SWEPTSURFACE",    "PLANESURFACE",
                                                        "NURBSURFACE"};
  if (kAcis.count(r.type)) {
    return std::none_of(r.groups.begin(), r.groups.end(), [](const dxf::Group& g) { return g.code == 1; });
  }
  return false;
}

// OBJECTS records that index or order other records: regenerated by readers, not kept.
bool isIndex(const dxf::Record& r) {
  static const std::set<std::string, std::less<>> kIndex{"SORTENTSTABLE", "SPATIAL_INDEX", "LAYER_INDEX", "IDBUFFER"};
  return kIndex.count(r.type) > 0;
}

bool isPaperSpace(const dxf::Record& r) {
  if (dxf::istartsWith(r.block, "*PAPER_SPACE")) return true;
  for (const auto& g : r.groups) {
    if (g.code == 0) break;
    if (g.code == 67 && dxf::trimmed(g.value) == "1") return true;
  }
  return false;
}

bool isRef(int code) { return dxf::valueType(code) == dxf::ValueType::Handle; }

// The records an OBJECTS record points to: owned objects and other references, not the back
// pointers to owners and reactors (330-339).
template <class F>
void forEachForwardRef(const dxf::Record& r, F&& f) {
  for (const auto& g : r.groups) {
    if (!isRef(g.code) || (g.code >= 330 && g.code <= 339)) continue;
    if (uint32_t h = dxf::parseHandle(dxf::trimmed(g.value))) f(h);
  }
}

// The groups kept for a dxf_raw record. Its own handle is the record's `handle`, and an entity's
// or table entry's owner is written by export: both are left out. References go through `ref`,
// which gives what dxf_raw data stores for one (see dxf_common.h).
template <class Ref>
std::vector<dxf::Group> rawGroups(const dxf::Record& r, Ref&& ref) {
  std::vector<dxf::Group> out;
  const bool objectRecord = r.section == "OBJECTS";
  const bool hatch = r.type == "HATCH" || r.type == "MPOLYGON";
  int braces = 0;
  bool ownerSeen = false, ownSeen = false;  // per (sub)record
  for (auto g : r.groups) {
    if (g.code == 0) ownerSeen = ownSeen = false;
    if (!ownSeen && (g.code == 5 || (g.code == 105 && r.type == "DIMSTYLE"))) {
      ownSeen = true;
      continue;
    }
    if (g.code == 102) {
      if (!g.value.empty() && g.value[0] == '{') {
        ++braces;
      } else if (braces > 0) {
        --braces;
      }
      out.push_back(std::move(g));
      continue;
    }
    if (g.code == 330 && !ownerSeen && braces == 0) {
      ownerSeen = true;
      if (!objectRecord) continue;
    } else if (hatch && g.code == 330 && braces == 0) {
      continue;  // associative boundary objects aren't kept (97 and 71 are zeroed below)
    }
    if (isRef(g.code)) g.value = ref(dxf::trimmed(g.value));
    out.push_back(std::move(g));
  }
  // Dimension styles aren't kept: the default one.
  if (r.type == "DIMENSION" || r.type == "ARC_DIMENSION" || r.type == "LARGE_RADIAL_DIMENSION" || r.type == "LEADER" ||
      r.type == "TOLERANCE") {
    for (auto& g : out) {
      if (g.code == 3) g.value = "Standard";
    }
  }
  if (hatch) {
    for (auto& g : out) {
      if (g.code == 97 || g.code == 71) g.value = "0";
    }
  }
  return out;
}

std::string groupValue(const dxf::Record& r, int code) {
  for (const auto& g : r.groups) {
    if (g.code == 0) break;
    if (g.code == code) return dxf::trimmed(g.value);
  }
  return {};
}

// ------------------------------------------------------------------ the libdxfrw adapter

// An insert's attribute: a text of its own, and the name of the field of the block it fills in.
struct Attribute {
  std::string tag, layer;
  Entity text;
};

struct DimStyleDef {
  std::string name;
  std::map<std::string, doc::Value> props;
};

// A slanted stroke's length, for the size DXF gives it.
constexpr double kTickSize = 2.8284271247461903;

struct Pending {
  Entity e;
  std::vector<Attribute> attributes;  // of an insert
  std::string layer;  // DXF layer name
  std::string block;  // owner block name; "" model space
  std::string style;  // of a dimension: the name of its style
  uint32_t handle = 0;
  size_t order = 0;  // file order (record index), for draw order
  size_t seq = 0;
};

// Sets an insert's fields from its attributes, as far as they are where the block has them, and
// takes those off the list. A field without one shows nothing, as in other programs.
void fillFields(Entity& insert, Point base, const std::vector<Entity>& fields, std::vector<Attribute>& attributes) {
  const auto number = [](const Entity& e, const char* k) { return std::get<double>(e.props.at(k)); };
  const auto text = [](const Entity& e, const char* k) { return std::get<std::string>(e.props.at(k)); };
  const auto at = [](const Entity& e) { return doc::vec(std::get<Point>(e.props.at("position"))); };
  const double turn = number(insert, "rotation"), sx = number(insert, "scale_x"), sy = number(insert, "scale_y");
  const auto m = geom2d::Affine::translate(-doc::vec(base))
                     .then(geom2d::Affine::scale(sx, sy))
                     .then(geom2d::Affine::rotate(turn / kRadToDeg))
                     .then(geom2d::Affine::translate(at(insert)));
  doc::Strings out;
  for (const Entity& f : fields) {
    const std::string tag = text(f, "tag");
    if (std::count_if(fields.begin(), fields.end(), [&](const Entity& o) { return text(o, "tag") == tag; }) > 1) {
      if (std::find(out.begin(), out.end(), tag) == out.end()) out.insert(out.end(), {tag, ""});
      continue;
    }
    const double height = number(f, "height") * std::fabs(sy);
    const geom2d::Vec2 where = m.apply(at(f));
    const auto a = std::find_if(attributes.begin(), attributes.end(), [&](const Attribute& x) {
      return x.tag == tag && sx > 0 && sy > 0 && std::fabs(sx - sy) < 1e-6 * sy && geom2d::dist(at(x.text), where) < 1e-3 * height &&
             std::fabs(number(x.text, "height") - height) < 1e-3 * height &&
             std::fabs(std::remainder(number(x.text, "rotation") - number(f, "rotation") - turn, 360)) < 0.01 &&
             text(x.text, "halign") == text(f, "halign") && text(x.text, "valign") == text(f, "valign");
    });
    out.push_back(tag);
    out.push_back(a == attributes.end() ? "" : text(a->text, "text"));
    if (a != attributes.end()) attributes.erase(a);
  }
  insert.props["fields"] = std::move(out);
}

struct LayerDef {
  std::string name;
  uint32_t rgba = 0xFFFFFFFF;
  bool visible = true, locked = false;
  std::string linetype = "continuous";
  int64_t lineweight = -3;
};

struct BlockDef {
  std::string name;
  Point base;
  bool xref = false;
};

struct LTypeDef {
  std::string name, desc;
  std::vector<double> pattern;  // mm
};

class Reader final : public DRW_Interface {
 public:
  // `dwg`: read from a DWG file, which has no DXF records to keep: what isn't modelled is left out.
  Reader(const dxf::Tokens& tokens, DxfReport& report, bool dwg = false)
      : tokens_(tokens), report_(report), dwg_(dwg) {
    for (size_t i = 0; i < tokens.records.size(); ++i) {
      if (tokens.records[i].handle) byHandle_.emplace(tokens.records[i].handle, i);
    }
  }

  // --- results
  double f = 1;  // mm per drawing unit
  int insunits = 0;
  std::string units = "mm";
  double ltscale = 1, dimscale = 1, dimtxt = 2.5, dimasz = 2.5, dimexo = 0.625, dimexe = 1.25, dimgap = 0.625;
  int dimdec = 2;
  double dimtsz = 0, dimrnd = 0, dimlfac = 1;
  std::string dimpost, dimtxsty;
  bool haveDimVars = false;
  std::string clayer;
  std::vector<LayerDef> layers;
  std::vector<BlockDef> blocks;
  std::vector<LTypeDef> ltypes;
  std::vector<DimStyleDef> dimStyles;
  std::vector<DRW_Group> dwgGroups;
  std::vector<Pending> pending;
  std::set<uint32_t> consumed;          // record handles that became AIO-CAD entities
  std::set<std::string> dimBlocks;      // *D blocks of converted dimensions
  std::map<std::string, size_t> failed; // modelled entities that didn't convert (no handle)
  std::set<uint32_t> failedHandles;     // ... with a handle: kept raw if allowed

  // The block of the active paper space layout, whose entities are in the ENTITIES section
  // with group 67 set. Added if the file has paper space entities but no such block.
  const std::string& paperBlock() {
    for (const auto& b : blocks) {
      if (dxf::iequals(b.name, "*Paper_Space")) return b.name;
    }
    BlockDef b;
    b.name = "*Paper_Space";
    blocks.push_back(b);
    return blocks.back().name;
  }

  // --- header and tables
  void addHeader(const DRW_Header* h) override {
    // DRW_Header's getters are private; its variables are public. From a DWG file they have no "$".
    auto var = [&](const char* k) -> const DRW_Variant* {
      auto it = h->vars.find(k);
      if (it == h->vars.end()) it = h->vars.find(k + 1);
      return it == h->vars.end() ? nullptr : it->second;
    };
    auto getInt = [&](const char* k, int& out) {
      const DRW_Variant* v = var(k);
      if (!v || v->type() != DRW_Variant::INTEGER) return false;
      out = v->i_val();
      return true;
    };
    auto getDouble = [&](const char* k, double& out) {
      const DRW_Variant* v = var(k);
      if (!v) return false;
      if (v->type() == DRW_Variant::DOUBLE) {
        out = v->d_val();
      } else if (v->type() == DRW_Variant::INTEGER) {
        out = v->i_val();
      } else {
        return false;
      }
      return std::isfinite(out);
    };
    int v = 0;
    if (getInt("$INSUNITS", v)) insunits = v;
    double d;
    if (getDouble("$LTSCALE", d) && d > 0) ltscale = d;
    auto dimvar = [&](const char* k, double& out) {
      if (getDouble(k, d) && d > 0) {
        out = d;
        haveDimVars = true;
      }
    };
    dimvar("$DIMSCALE", dimscale);
    dimvar("$DIMTXT", dimtxt);
    dimvar("$DIMASZ", dimasz);
    if (getDouble("$DIMEXO", d) && d >= 0) dimexo = d;
    if (getDouble("$DIMEXE", d) && d >= 0) dimexe = d;
    if (getDouble("$DIMGAP", d)) dimgap = std::fabs(d);
    if (getInt("$DIMDEC", v) && v >= 0 && v <= 8) dimdec = v;
    if (getDouble("$DIMTSZ", d) && d > 0) dimtsz = d;
    if (getDouble("$DIMRND", d) && d > 0) dimrnd = d;
    if (getDouble("$DIMLFAC", d) && d != 0) dimlfac = std::fabs(d);
    if (const DRW_Variant* c = var("$DIMPOST"); c && c->type() == DRW_Variant::STRING) dimpost = dxf::validUtf8(c->c_str());
    if (const DRW_Variant* c = var("$DIMTXSTY"); c && c->type() == DRW_Variant::STRING) dimtxsty = dxf::validUtf8(c->c_str());
    if (const DRW_Variant* c = var("$CLAYER"); c && c->type() == DRW_Variant::STRING) clayer = dxf::validUtf8(c->c_str());
    f = dxf::mmPerUnit(insunits);
    if (f == 0) {
      f = 1;
      if (insunits != 0) report_.notes.push_back("The drawing's units (" + std::to_string(insunits) + ") aren't supported: read as millimetres.");
      else report_.notes.push_back("The drawing has no units: read as millimetres.");
    }
    units = dxf::documentUnits(insunits);
  }

  void addLType(const DRW_LType& d) override {
    const std::string name = dxf::validUtf8(d.name);
    if (dxf::builtinLineType(name)) return;  // built-in (or ByLayer/ByBlock/Continuous)
    LTypeDef t;
    t.name = name;
    t.desc = dxf::validUtf8(d.desc);
    for (double x : d.path) {
      if (std::isfinite(x)) t.pattern.push_back(x * f);
    }
    ltypes.push_back(std::move(t));
  }

  void addLayer(const DRW_Layer& d) override {
    LayerDef l;
    l.name = dxf::validUtf8(d.name);
    if (l.name.empty()) return;
    l.rgba = colourOf(std::abs(d.color), d.color24, 0xFFFFFFFF);
    l.visible = d.color >= 0 && !(d.flags & 1);  // off or frozen
    l.locked = (d.flags & 4) != 0;
    l.linetype = lineTypeOf(d.lineType, "continuous");
    l.lineweight = weightOf(d.lWeight, -3);
    if (l.lineweight < 0) l.lineweight = -3;  // a layer can't be by layer
    layers.push_back(std::move(l));
  }

  // How dimensions look in the style, as properties of a `dim_style`. An arrow of another shape than
  // ours stays an arrow.
  // (Read first and worked out later: a DWG file's units may come after its tables.)
  void addDimStyle(const DRW_Dimstyle& d) override { dimStylesRead_.push_back(d); }
  void finishDimStyles() {
    for (const DRW_Dimstyle& d : dimStylesRead_) finish(d);
  }
  void finish(const DRW_Dimstyle& d) {
    DimStyleDef s;
    s.name = dxf::validUtf8(d.name);
    const double scale = d.dimscale > 0 && std::isfinite(d.dimscale) ? d.dimscale * f : f;
    const auto len = [&](double x, double k, double lo, double otherwise) {
      x = std::fabs(x) * k;
      return std::isfinite(x) && x >= lo ? std::min(x, doc::kMaxLength) : otherwise;
    };
    const double text = len(d.dimtxt, scale, 1e-6, 2.5);
    s.props["dim_text_height"] = text;
    s.props["dim_arrow_size"] = d.dimtsz > 0 ? len(d.dimtsz * kTickSize, scale, 1e-6, text) : len(d.dimasz, scale, 1e-6, text);
    s.props["dim_ext_offset"] = len(d.dimexo, scale, 0, 0);
    s.props["dim_ext_beyond"] = len(d.dimexe, scale, 0, 0);
    s.props["dim_text_gap"] = len(d.dimgap, scale, 0, 0);
    s.props["dim_precision"] = int64_t{std::clamp(d.dimdec, 0, 8)};
    s.props["dim_rounding"] = len(d.dimrnd, f, 0, 0);
    s.props["dim_factor"] = std::isfinite(d.dimlfac) && std::fabs(d.dimlfac) >= 1e-6 ? std::min(std::fabs(d.dimlfac), 1e6) : 1.0;
    s.props["dim_suffix"] = suffixOf(dxf::validUtf8(d.dimpost));
    s.props["dim_tip"] = std::string(d.dimtsz > 0 ? "tick" : tipOf(s.name, dxf::validUtf8(d.dimblk)));
    s.props["dim_font"] = dimFontOf(d);
    if (s.name.empty() || s.name.size() > 255) return;
    dimStyles.push_back(std::move(s));
  }
  // What is written after a length: a format "<> mm", or only what follows. Its codes aren't ours.
  static std::string suffixOf(const std::string& post) {
    const size_t at = post.find("<>");
    const std::string s = at == std::string::npos ? post : post.substr(at + 2);
    return s.size() > 64 || s.find('\\') != std::string::npos ? std::string() : s;
  }
  // An arrow block's shape. Since R2000 a style has its handle, not its name.
  const char* tipOf(const std::string& style, std::string block) const {
    if (block.empty()) {
      for (const auto& r : tokens_.records) {
        if (r.section != "TABLES" || r.type != "DIMSTYLE" || !dxf::iequals(r.name, style)) continue;
        const uint32_t h = dxf::parseHandle(dxf::trimmed(groupValue(r, 342)));
        if (const auto it = h ? byHandle_.find(h) : byHandle_.end(); it != byHandle_.end()) block = tokens_.records[it->second].name;
      }
    }
    for (char& c : block) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (block.find("TICK") != std::string::npos || block.find("OBLIQUE") != std::string::npos) return "tick";
    if (block.find("DOT") != std::string::npos) return "dot";
    return block == "_NONE" ? "none" : "arrow";
  }
  // (Of a DWG file. In DXF they are found in the records, with the dictionary that names them.)
  void addGroup(const DRW_Group& d) override {
    if (dwg_) dwgGroups.push_back(d);
  }
  void addVport(const DRW_Vport&) override {}
  // Which of our fonts is like that of a text style: TrueType fonts are drawn as Noto Sans.
  void addTextStyle(const DRW_Textstyle& d) override {
    std::string file = d.font;
    for (char& c : file) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const auto ends = [&](const char* e) { return file.ends_with(e); };
    std::string font = "standard";
    if (ends(".ttf") || ends(".ttc") || ends(".otf") || (file.empty() && d.fontFamily != 0)) {
      const bool bold = (d.fontFamily & 0x2000000) != 0 || ends("bd.ttf") || ends("b.ttf") || file.find("bold") != std::string::npos;
      font = bold ? "sans-bold" : "sans";
    } else if (file.starts_with("simplex") || file.starts_with("romans") || file.starts_with("romand")) {
      font = "simplex";
    }
    fontOfStyle_[upper(dxf::validUtf8(d.name))] = font;
    if (d.handle) fontOfHandle_[d.handle] = font;
  }
  std::string fontOf(const std::string& style) const {
    const auto it = fontOfStyle_.find(upper(dxf::validUtf8(style)));
    return it == fontOfStyle_.end() ? "standard" : it->second;
  }
  std::string dimFontOf(const DRW_Dimstyle& d) const {
    const uint32_t h = d.dimtxstyH.ref ? d.dimtxstyH.ref : dxf::parseHandle(d.dimtxsty);
    const auto it = fontOfHandle_.find(h);
    return it != fontOfHandle_.end() ? it->second : fontOf(d.dimtxsty);
  }
  std::map<std::string, std::string> fontOfStyle_;
  std::map<uint32_t, std::string> fontOfHandle_;
  void addAppId(const DRW_AppId&) override {}

  // --- blocks
  void addBlock(const DRW_Block& d) override {
    const std::string name = dxf::validUtf8(d.name);
    block_ = name;
    // Paper space layouts are blocks named *Paper_Space...: kept, not shown (layouts are M6).
    if (dxf::istartsWith(name, "*MODEL_SPACE")) return;
    BlockDef b;
    b.name = name;
    b.base = pt(d.basePoint);
    b.xref = (d.flags & 4) != 0;
    if (b.xref) report_.notes.push_back("Block '" + name + "' is an external reference: its drawing isn't loaded.");
    blocks.push_back(b);
  }
  void setBlock(int) override {}
  void endBlock() override {
    block_.clear();
  }

  // --- entities
  void addPoint(const DRW_Point& d) override {
    run(d, "POINT", [&](Entity& e) {
      e = with(blank("point"), e);
      e.props["position"] = pt(d.basePoint);
    });
  }
  void addLine(const DRW_Line& d) override {
    run(d, "LINE", [&](Entity& e) {
      e = with(blank("line"), e);
      e.props["start"] = pt(d.basePoint);
      e.props["end"] = pt(d.secPoint);
    });
  }
  void addRay(const DRW_Ray& d) override { notModelled(d, "RAY"); }
  void addXline(const DRW_Xline& d) override { notModelled(d, "XLINE"); }
  void addCircle(const DRW_Circle& d) override {
    run(d, "CIRCLE", [&](Entity& e) {
      e = with(blank("circle"), e);
      e.props["centre"] = pt(d.basePoint);
      e.props["radius"] = d.radious * f;
    });
  }
  void addArc(const DRW_Arc& d) override {
    run(d, "ARC", [&](Entity& e) {
      e = with(blank("arc"), e);
      e.props["centre"] = pt(d.basePoint);
      e.props["radius"] = d.radious * f;
      e.props["start_angle"] = deg(d.staangle);
      e.props["end_angle"] = deg(d.endangle);
    });
  }
  void addEllipse(const DRW_Ellipse& d) override {
    run(d, "ELLIPSE", [&](Entity& e) {
      e = with(blank("ellipse"), e);
      e.props["centre"] = pt(d.basePoint);
      e.props["major"] = pt(d.secPoint);
      e.props["ratio"] = d.ratio;
      double t0 = d.staparam, t1 = d.endparam;
      if (std::fabs(t1 - t0) >= 2 * geom2d::kPi - 1e-9 || (t0 == 0 && t1 == 0)) {
        t0 = 0;
        t1 = 2 * geom2d::kPi;
      }
      e.props["start_param"] = t0 * kRadToDeg;
      e.props["end_param"] = t1 * kRadToDeg;
    });
  }
  void addLWPolyline(const DRW_LWPolyline& d) override {
    run(d, "LWPOLYLINE", [&](Entity& e) {
      e = with(blank("polyline"), e);
      const bool mirrored = d.haveExtrusion && d.extPoint.z < 0;
      Points v;
      // AIO-CAD polylines have one width: the constant width, or the vertices' if they agree.
      double w = d.width;
      bool same = true;
      for (const auto& p : d.vertlist) {
        v.push_back({p->x * f, p->y * f, mirrored ? -p->bulge : p->bulge});
        same = same && p->stawidth == p->endwidth && p->stawidth == d.vertlist.front()->stawidth;
      }
      if (w == 0 && same && !d.vertlist.empty()) w = d.vertlist.front()->stawidth;
      e.props["vertices"] = v;
      e.props["closed"] = (d.flags & 1) != 0;
      e.props["width"] = std::fabs(w) * f;
    });
  }
  void addPolyline(const DRW_Polyline& d) override {
    run(d, "POLYLINE", [&](Entity& e) {
      if (d.flags & (16 | 64)) throw Error(ErrorKind::InvalidArgument, "mesh");  // kept raw
      e = with(blank("polyline"), e);
      const bool mirrored = !(d.flags & 8) && d.haveExtrusion && d.extPoint.z < 0;
      Points v;
      for (const auto& p : d.vertlist) {
        if (p->flags & 16) continue;  // a spline frame control point, not on the curve
        v.push_back({p->basePoint.x * f, p->basePoint.y * f, (d.flags & 8) ? 0.0 : (mirrored ? -p->bulge : p->bulge)});
      }
      if (d.flags & 8) flattened_++;
      e.props["vertices"] = v;
      e.props["closed"] = (d.flags & 1) != 0;
      e.props["width"] = d.defstawidth == d.defendwidth ? std::fabs(d.defstawidth) * f : 0.0;
    });
  }
  void addSpline(const DRW_Spline* d) override {
    run(*d, "SPLINE", [&](Entity& e) {
      e = with(blank("spline"), e);
      Points fit;
      for (const auto& p : d->fitlist) fit.push_back({p->x * f, p->y * f, 0});
      if (!d->controllist.empty()) {
        Points poles;
        const bool weighted = d->weightlist.size() == d->controllist.size();
        for (size_t i = 0; i < d->controllist.size(); ++i) {
          const auto& p = d->controllist[i];
          poles.push_back({p->x * f, p->y * f, weighted ? d->weightlist[i] : 1.0});
        }
        e.props["degree"] = int64_t{d->degree};
        e.props["poles"] = poles;
        e.props["knots"] = doc::Numbers(d->knotslist.begin(), d->knotslist.end());
      } else {
        // Fit points only: interpolate them (AutoCAD keeps both).
        std::vector<geom2d::Vec2> q;
        for (const auto& p : fit) q.push_back({p.x, p.y});
        const geom2d::Spline s = geom2d::interpolate(q, std::clamp(d->degree, 1, 3));
        for (const auto& [k, val] : doc::propsOf(geom2d::Curve{s})) e.props[k] = val;
      }
      e.props["fit"] = fit;
      e.props["closed"] = (d->flags & 1) != 0;
    });
  }
  void addKnot(const DRW_Entity&) override {}
  void addInsert(const DRW_Insert& d) override {
    run(d, "INSERT", [&](Entity& e) {
      e = with(blank("insert"), e);
      inserts_.push_back(dxf::validUtf8(d.name));
      const bool mirrored = d.haveExtrusion && d.extPoint.z < 0;
      Point p = pt(d.basePoint);
      double rot = deg(d.angle), sx = d.xscale;
      if (mirrored) {
        p.x = -p.x;
        rot = -rot;
        sx = -sx;
      }
      e.props["position"] = p;
      e.props["scale_x"] = sx;
      e.props["scale_y"] = d.yscale;
      e.props["rotation"] = rot;
      e.name = inserts_.back();  // resolved to the block ref when the document is built
      // MINSERT arrays become one insert per cell.
      const int cols = std::clamp(d.colcount, 1, 1000), rows = std::clamp(d.rowcount, 1, 1000);
      if (cols * rows > 1 && cols * rows <= 10000) {
        const double a = rot / kRadToDeg;
        for (int r = 0; r < rows; ++r) {
          for (int c = 0; c < cols; ++c) {
            if (r == 0 && c == 0) continue;
            Entity copy = e;
            const double dx = c * d.colspace * f, dy = r * d.rowspace * f;
            copy.props["position"] = Point{p.x + dx * std::cos(a) - dy * std::sin(a), p.y + dx * std::sin(a) + dy * std::cos(a)};
            extra_.push_back(std::move(copy));
          }
        }
      }
      for (const auto& att : d.attlist) {
        if (!att || (att->attribFlags & 1)) continue;  // invisible
        Entity t = blank("text");
        if (!textProps(*att, t)) continue;
        try {
          checkEntity(t);
        } catch (const Error&) {
          continue;
        }
        attribs_.push_back({dxf::validUtf8(att->tag), dxf::validUtf8(att->layer), std::move(t)});
      }
    });
  }
  // A block's attribute definition is a field of it, unless there is more to it: invisible,
  // constant or with several lines.
  void addAttDef(const DRW_Attdef& d) override {
    if (block_.empty() || (d.attribFlags & 3) || d.mtext) return notModelled(d, "ATTDEF");
    run(d, "ATTDEF", [&](Entity& e) {
      e = with(blank("field"), e);
      Entity t = blank("text");
      DRW_Text shown = d;
      if (shown.text.empty()) shown.text = "-";
      textProps(shown, t);
      for (const char* k : {"position", "height", "rotation", "halign", "valign", "font"}) e.props[k] = t.props.at(k);
      e.props["text"] = d.text.empty() ? std::string() : std::get<std::string>(t.props.at("text"));
      e.props["tag"] = dxf::validUtf8(d.tag);
      e.props["prompt"] = dxf::validUtf8(d.prompt);
    });
  }
  void addTrace(const DRW_Trace& d) override { notModelled(d, "TRACE"); }
  void add3dFace(const DRW_3Dface& d) override { notModelled(d, "3DFACE"); }
  void addSolid(const DRW_Solid& d) override { notModelled(d, "SOLID"); }
  void addMText(const DRW_MText& d) override {
    run(d, "MTEXT", [&](Entity& e) {
      e = with(blank("text"), e);
      e.props["position"] = pt(d.basePoint);
      e.props["height"] = d.height * f;
      e.props["rotation"] = d.angle;  // libdxfrw: degrees (from code 50 or the x-axis vector)
      e.props["text"] = dxf::validUtf8(plainMText(d.text));
      e.props["multiline"] = true;
      e.props["font"] = fontOf(d.style);
      static const char* kH[] = {"left", "center", "right"};
      static const char* kV[] = {"top", "middle", "bottom"};
      const int a = std::clamp(static_cast<int>(d.textgen), 1, 9) - 1;
      e.props["halign"] = std::string(kH[a % 3]);
      e.props["valign"] = std::string(kV[a / 3]);
      e.props["width"] = std::fabs(d.widthscale) * f;
    });
  }
  void addText(const DRW_Text& d) override {
    run(d, "TEXT", [&](Entity& e) {
      e = with(blank("text"), e);
      if (!textProps(d, e)) throw Error(ErrorKind::InvalidArgument, "empty text");
    });
  }
  void addDimAlign(const DRW_DimAligned* d) override {
    dimension(d, [&](Entity& e) {
      auto* x = const_cast<DRW_DimAligned*>(d);
      e.props["kind"] = std::string("aligned");
      e.props["points"] = Points{pw(pt(x->getDef1Point())), pw(pt(x->getDef2Point())), pw(pt(x->getDefPoint()))};
    });
  }
  void addDimLinear(const DRW_DimLinear* d) override {
    dimension(d, [&](Entity& e) {
      auto* x = const_cast<DRW_DimLinear*>(d);
      e.props["kind"] = std::string("linear");
      e.props["points"] = Points{pw(pt(x->getDef1Point())), pw(pt(x->getDef2Point())), pw(pt(x->getDefPoint()))};
      e.props["rotation"] = x->getAngle();
    });
  }
  void addDimRadial(const DRW_DimRadial* d) override {
    dimension(d, [&](Entity& e) {
      auto* x = const_cast<DRW_DimRadial*>(d);
      e.props["kind"] = std::string("radial");
      e.props["points"] = Points{pw(pt(x->getCenterPoint())), pw(pt(x->getDiameterPoint())), pw(pt(x->getTextPoint()))};
    });
  }
  void addDimDiametric(const DRW_DimDiametric* d) override {
    dimension(d, [&](Entity& e) {
      auto* x = const_cast<DRW_DimDiametric*>(d);
      e.props["kind"] = std::string("diameter");
      e.props["points"] = Points{pw(pt(x->getDiameter2Point())), pw(pt(x->getDiameter1Point())), pw(pt(x->getTextPoint()))};
    });
  }
  void addDimAngular(const DRW_DimAngular* d) override {
    dimension(d, [&](Entity& e) {
      auto* x = const_cast<DRW_DimAngular*>(d);
      const Point a1 = pt(x->getFirstLine1()), a2 = pt(x->getFirstLine2());
      const Point b1 = pt(x->getSecondLine1()), b2 = pt(x->getSecondLine2());
      const double rx = a2.x - a1.x, ry = a2.y - a1.y, sx = b2.x - b1.x, sy = b2.y - b1.y;
      const double den = rx * sy - ry * sx;
      if (std::fabs(den) < 1e-12 * (std::hypot(rx, ry) * std::hypot(sx, sy) + 1e-300)) {
        throw Error(ErrorKind::InvalidArgument, "parallel lines");
      }
      const double t = ((b1.x - a1.x) * sy - (b1.y - a1.y) * sx) / den;
      const Point v{a1.x + t * rx, a1.y + t * ry};
      auto far = [&](Point p, Point q) {
        return std::hypot(p.x - v.x, p.y - v.y) >= std::hypot(q.x - v.x, q.y - v.y) ? p : q;
      };
      e.props["kind"] = std::string("angular");
      e.props["points"] = Points{pw(v), pw(far(a1, a2)), pw(far(b1, b2)), pw(pt(x->getDimPoint()))};
    });
  }
  void addDimAngular3P(const DRW_DimAngular3p* d) override {
    dimension(d, [&](Entity& e) {
      auto* x = const_cast<DRW_DimAngular3p*>(d);
      e.props["kind"] = std::string("angular");
      e.props["points"] = Points{pw(pt(x->getVertexPoint())), pw(pt(x->getFirstLine())), pw(pt(x->getSecondLine())), pw(pt(x->getDimPoint()))};
    });
  }
  void addDimOrdinate(const DRW_DimOrdinate* d) override {
    dimension(d, [&](Entity& e) {
      auto* x = const_cast<DRW_DimOrdinate*>(d);
      e.props["kind"] = std::string("ordinate");
      e.props["rotation"] = d->type & 64 ? 0.0 : 90.0;
      e.props["points"] = Points{pw(pt(x->getOriginPoint())), pw(pt(x->getFirstLine())), pw(pt(x->getSecondLine()))};
    });
  }
  void addDimArc(const DRW_DimArc* d) override { notModelled(*d, "ARC_DIMENSION"); }
  void addLeader(const DRW_Leader* d) override { notModelled(*d, "LEADER"); }
  // libdxfrw passes a table on as the insert of its block by default: kept as a table instead.
  void addTable(const DRW_Table& d) override { notModelled(d, "ACAD_TABLE"); }
  void addHatch(const DRW_Hatch* d) override {
    // Line, arc and polyline boundaries with solid or line pattern fills. Gradients, ellipse and
    // spline edges, and hatches off the XY plane stay raw (kept for export, not drawn).
    run(*d, "HATCH", [&](Entity& e) {
      const auto keepRaw = [](const char* why) { throw Error(ErrorKind::InvalidArgument, why); };
      if (d->isGradient) keepRaw("gradient");
      if (std::fabs(d->extPoint.x) >= 1.0 / 64 || std::fabs(d->extPoint.y) >= 1.0 / 64) keepRaw("tilted");
      const bool mirrored = d->haveExtrusion && d->extPoint.z < 0;
      e = with(blank("hatch"), e);
      // Style 2 ("ignore") hatches only the outermost loops.
      bool outerOnly = false;
      if (d->hstyle == 2) {
        for (const auto& l : d->looplist) outerOnly = outerOnly || (l && (l->type & (1 | 16)));
      }
      Points v;
      doc::Numbers loops;
      const double tol = 1e-6 * f;
      for (const auto& loop : d->looplist) {
        if (!loop || (outerOnly && !(loop->type & (1 | 16)))) continue;
        Points lv;
        Point end;  // of the last edge
        auto edge = [&](Point a, Point b, double bulge) {
          if (!lv.empty()) {
            if (std::hypot(end.x - a.x, end.y - a.y) > tol && std::hypot(end.x - b.x, end.y - b.y) <= tol) {
              std::swap(a, b);  // drawn the other way
              bulge = -bulge;
            }
          }
          if (std::hypot(b.x - a.x, b.y - a.y) <= tol) return;
          lv.push_back({a.x, a.y, bulge});
          end = b;
        };
        if (loop->type & 2) {
          const auto* pl = loop->objlist.empty() ? nullptr : dynamic_cast<const DRW_LWPolyline*>(loop->objlist[0].get());
          if (!pl) continue;
          for (const auto& q : pl->vertlist) {
            if (q) lv.push_back({q->x * f, q->y * f, q->bulge});
          }
        } else {
          for (const auto& o : loop->objlist) {
            if (!o) continue;
            if (o->eType == DRW::LINE) {
              const auto* l = static_cast<const DRW_Line*>(o.get());
              edge(pt(l->basePoint), pt(l->secPoint), 0);
            } else if (o->eType == DRW::ARC) {
              const auto* a = static_cast<const DRW_Arc*>(o.get());
              // Clockwise edges store their angles mirrored (as AutoCAD writes them).
              double sweep = std::fmod(a->endangle - a->staangle, 2 * geom2d::kPi);
              if (sweep <= 1e-12) sweep += 2 * geom2d::kPi;
              const double a0 = a->isccw ? a->staangle : -a->staangle;
              if (!a->isccw) sweep = -sweep;
              const Point c = pt(a->basePoint);
              const double r = a->radious * f;
              auto at = [&](double t) { return Point{c.x + r * std::cos(t), c.y + r * std::sin(t)}; };
              if (std::fabs(sweep) >= 2 * geom2d::kPi - 1e-9) {  // a full circle: two halves
                const double half = sweep / 2;
                edge(at(a0), at(a0 + half), std::tan(half / 4));
                edge(at(a0 + half), at(a0 + sweep), std::tan(half / 4));
              } else {
                edge(at(a0), at(a0 + sweep), std::tan(sweep / 4));
              }
            } else {
              keepRaw("curved edge");  // ellipse or spline
            }
          }
        }
        if (lv.size() < 2) continue;
        loops.push_back(double(lv.size()));
        v.insert(v.end(), lv.begin(), lv.end());
      }
      if (loops.empty()) keepRaw("no boundary");
      doc::Numbers lines;
      for (const auto& l : d->patternLines) {
        if (l.dashList.size() > 64) keepRaw("dashes");
        double ang = deg(l.angle), bx = l.baseX * f, ox = l.offsetX * f;
        if (mirrored) {
          ang = 180 - ang;
          bx = -bx;
          ox = -ox;
        }
        lines.insert(lines.end(), {ang, bx, l.baseY * f, ox, l.offsetY * f, double(l.dashList.size())});
        for (double x : l.dashList) lines.push_back(x * f);
      }
      if (mirrored) {
        for (auto& q : v) {
          q.x = -q.x;
          q.w = -q.w;
        }
      }
      std::string name = dxf::validUtf8(d->name);
      std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return char(std::toupper(ch)); });
      if (d->solid || name.empty()) name = "SOLID";
      if (name.size() > 64) name.resize(64);
      e.props["vertices"] = v;
      e.props["loops"] = loops;
      e.props["pattern"] = name;
      e.props["scale"] = d->scale > 0 && d->scale <= 1e6 ? d->scale : 1.0;
      e.props["angle"] = std::remainder(mirrored ? 180 - deg(d->angle) : deg(d->angle), 360.0);
      e.props["pattern_lines"] = name == "SOLID" ? doc::Numbers{} : lines;
    });
  }
  void addViewport(const DRW_Viewport&) override {}
  void addImage(const DRW_Image*) override {}
  void linkImage(const DRW_ImageDef*) override {}
  void addComment(const char*) override {}
  void addPlotSettings(const DRW_PlotSettings*) override {}

  // --- writer side: unused
  void writeHeader(DRW_Header&) override {}
  void writeBlocks() override {}
  void writeBlockRecords() override {}
  void writeEntities() override {}
  void writeLTypes() override {}
  void writeLayers() override {}
  void writeTextstyles() override {}
  void writeVports() override {}
  void writeDimstyles() override {}
  void writeObjects() override {}
  void writeAppId() override {}

  size_t flattened() const { return flattened_; }

 private:
  Point pt(const DRW_Coord& c) const { return {c.x * f, c.y * f}; }
  static doc::PointW pw(Point p) { return {p.x, p.y, 0}; }
  static double deg(double rad) { return rad * kRadToDeg; }

  static uint32_t colourOf(int aci, int color24, uint32_t byLayer) {
    if (color24 >= 0) return (static_cast<uint32_t>(color24 & 0xFFFFFF) << 8) | 0xFF;
    if (aci >= 1 && aci <= 255) return (dxf::kAciRgb[aci] << 8) | 0xFF;
    return byLayer;
  }

  std::string lineTypeOf(const std::string& dxfName, const char* fallback) {
    const std::string n = dxf::validUtf8(dxfName);
    if (auto b = dxf::builtinLineType(n)) return b->empty() && std::string(fallback) == "continuous" ? "continuous" : *b;
    return n.size() <= 64 ? n : std::string(fallback);
  }

  static int64_t weightOf(DRW_LW_Conv::lineWidth w, int64_t fallback) {
    const int v = DRW_LW_Conv::lineWidth2dxfInt(w);
    return doc::validLineWeight(v) ? v : fallback;
  }

  // The properties every drawing entity has.
  Entity common(const DRW_Entity& d) {
    Entity e;
    e.props["colour"] = doc::Colour{colourOf(d.color, d.color24, 0)};
    e.props["linetype"] = lineTypeOf(d.lineType, "");
    e.props["lineweight"] = weightOf(d.lWeight, -1);
    return e;
  }

  // `base` with the properties already set on `e` (the common ones).
  static Entity with(Entity base, const Entity& e) {
    for (const auto& [k, v] : e.props) base.props[k] = v;
    return base;
  }

  template <class F>
  void run(const DRW_Entity& d, const char* type, F&& fill) {
    const size_t order = orderOf(d.handle);
    Pending p;
    p.e = common(d);
    p.layer = dxf::validUtf8(d.layer);
    p.block = block_.empty() && d.space == DRW::PaperSpace ? paperBlock() : block_;
    p.handle = d.handle;
    p.order = order;
    p.seq = seq_++;
    inserts_.clear();
    extra_.clear();
    attribs_.clear();
    try {
      fill(p.e);
      checkEntity(p.e);
    } catch (const Error&) {
      if (d.handle) {
        failedHandles.insert(d.handle);
      } else {
        failed[type]++;
      }
      return;
    }
    consume(d.handle);
    p.attributes = std::move(attribs_);
    pending.push_back(p);
    p.attributes.clear();
    for (auto& x : extra_) {
      p.e = std::move(x);
      p.seq = seq_++;
      pending.push_back(p);
    }
  }

  template <class D, class F>
  void dimension(const D* d, F&& fill) {
    const std::string block = dxf::validUtf8(const_cast<D*>(d)->getName());
    const size_t before = pending.size();
    run(*d, "DIMENSION", [&](Entity& e) {
      e = with(blank("dimension"), e);
      fill(e);
      std::string text = dxf::validUtf8(plainMText(const_cast<D*>(d)->getText()));
      e.props["text"] = text;
    });
    if (pending.size() == before) return;
    pending.back().style = dxf::validUtf8(const_cast<D*>(d)->getStyle());
    if (!block.empty()) dimBlocks.insert(block);
  }

  // The token pre-pass keeps the record (dxf_raw) or reports it.
  void notModelled(const DRW_Entity&, const char* type) {
    if (dwg_) report_.leftOut[type]++;  // DXF: kept or left out from its records
  }
  // DWG data sections libdxfrw doesn't model, such as the data store of 3D solids
  // (AcDb:AcDsPrototype_1b): left out, since they mean nothing without the objects that use them.
  void addRawDwgSection(const DRW_RawDwgSection& d) override {
    if (dwg_) report_.leftOut[d.m_name.empty() ? std::string("DWG data section") : d.m_name]++;
  }

  // libdxfrw takes any number in a file for an alignment. Reading one that isn't any is undefined.
  template <class T>
  static T known(const T& read, T last, T otherwise) {
    return std::bit_cast<unsigned>(read) <= static_cast<unsigned>(last) ? read : otherwise;
  }

  bool textProps(const DRW_Text& d, Entity& e) {
    const auto alignH = known(d.alignH, DRW_Text::HFit, DRW_Text::HLeft);
    const auto alignV = known(d.alignV, DRW_Text::VTop, DRW_Text::VBaseLine);
    const std::string s = dxf::validUtf8(plainText(d.text));
    if (s.empty()) return false;
    // Left-baseline text is placed at its first point; every other alignment at the second.
    const bool fitted = alignH == DRW_Text::HAligned || alignH == DRW_Text::HFit;
    const bool aligned = alignH != DRW_Text::HLeft || alignV != DRW_Text::VBaseLine;
    Point p = pt(aligned && !fitted ? d.secPoint : d.basePoint);
    double rot = d.angle;
    if (fitted) {
      const Point q = pt(d.secPoint);
      if (std::hypot(q.x - p.x, q.y - p.y) > 0) rot = std::atan2(q.y - p.y, q.x - p.x) * kRadToDeg;
    }
    if (d.haveExtrusion && d.extPoint.z < 0) {
      p.x = -p.x;
      rot = 180 - rot;
    }
    e.props["font"] = fontOf(d.style);
    std::string h = "left", v = "baseline";
    switch (alignH) {
      case DRW_Text::HCenter: h = "center"; break;
      case DRW_Text::HRight: h = "right"; break;
      case DRW_Text::HMiddle: h = "center"; v = "middle"; break;
      default: break;
    }
    if (alignH != DRW_Text::HMiddle && !fitted) {
      switch (alignV) {
        case DRW_Text::VBottom: v = "bottom"; break;
        case DRW_Text::VMiddle: v = "middle"; break;
        case DRW_Text::VTop: v = "top"; break;
        default: break;
      }
    }
    e.props["position"] = p;
    e.props["height"] = d.height * f;
    e.props["rotation"] = rot;
    e.props["text"] = s;
    e.props["halign"] = h;
    e.props["valign"] = v;
    return true;
  }

  // Validates an entity before its refs are resolved: they point to stand-ins of the right type.
  static void checkEntity(Entity& e) {
    static const Entity kLayer = [] {
      Entity x;
      x.type = "layer";
      return x;
    }();
    static const Entity kBlock = [] {
      Entity x;
      x.type = "block";
      return x;
    }();
    e.props["layer"] = Ref{1};
    e.props["owner"] = Ref{0};
    if (e.type == "insert") e.props["block"] = Ref{2};
    doc::validateEntity(e, [](EntityId id) -> const Entity* { return id == 1 ? &kLayer : id == 2 ? &kBlock : nullptr; });
  }

  size_t orderOf(uint32_t handle) {
    auto it = byHandle_.find(handle);
    if (handle && it != byHandle_.end()) lastOrder_ = it->second;
    return lastOrder_;
  }
  void consume(uint32_t handle) {
    if (handle) consumed.insert(handle);
  }

  const dxf::Tokens& tokens_;
  DxfReport& report_;
  bool dwg_ = false;
  std::unordered_map<uint32_t, size_t> byHandle_;
  std::string block_;
  std::vector<DRW_Dimstyle> dimStylesRead_;
  size_t lastOrder_ = 0, seq_ = 0, flattened_ = 0;
  std::vector<std::string> inserts_;
  std::vector<Entity> extra_;
  std::vector<Attribute> attribs_;

 public:
  size_t attribTexts_ = 0;
};

}  // namespace

namespace {

std::string versionName(DRW::Version v) {
  switch (v) {
    case DRW::AC1006: return "AC1006";
    case DRW::AC1009: return "AC1009";
    case DRW::AC1012: return "AC1012";
    case DRW::AC1014: return "AC1014";
    case DRW::AC1015: return "AC1015";
    case DRW::AC1018: return "AC1018";
    case DRW::AC1021: return "AC1021";
    case DRW::AC1024: return "AC1024";
    case DRW::AC1027: return "AC1027";
    case DRW::AC1032: return "AC1032";
    case DRW::UNKNOWNV: return "";
    default: return "AC1004";  // R9 and earlier
  }
}

// The pictures of the drawing by their definition's handle, if all of them are in this folder and can
// be read; else none: images are kept as they are then, with all they need.
std::map<uint32_t, media::PicturePtr> picturesOf(const std::vector<dxf::Record>& records, const std::filesystem::path& folder) {
  std::set<uint32_t> wanted;
  std::map<uint32_t, media::PicturePtr> out;
  for (const auto& r : records) {
    if (r.type == "IMAGE" && (r.section == "ENTITIES" || r.section == "BLOCKS")) wanted.insert(dxf::parseHandle(dxf::trimmed(groupValue(r, 340))));
  }
  for (const auto& r : records) {
    if (r.section != "OBJECTS" || r.type != "IMAGEDEF" || !wanted.count(r.handle)) continue;
    // Paths in the file are another computer's: only the name counts.
    std::string name = groupValue(r, 1);
    name = name.substr(name.find_last_of("/\\") + 1);
    if (name.empty() || name == "." || name == "..") return {};
    try {
      const std::u8string at = (folder / dxf::pathOf(name)).u8string();
      out[r.handle] = media::readPicture(readFile({at.begin(), at.end()}, media::kMaxPictureBytes));
    } catch (const std::exception&) {
      return {};
    }
  }
  return out.size() == wanted.size() ? out : std::map<uint32_t, media::PicturePtr>();
}

// Where an IMAGE shows its picture. False if it has no size. A mirrored one is shown unmirrored.
bool placePicture(const dxf::Record& r, const media::Picture& p, double f, Entity& e) {
  const auto n = [&](int code) { return std::strtod(groupValue(r, code).c_str(), nullptr) * f; };
  const auto across = n(13) / f, down = n(23) / f;
  const geom2d::Vec2 o{n(10), n(20)}, u = geom2d::Vec2{n(11), n(21)} * across, v = geom2d::Vec2{n(12), n(22)} * down;
  // Others show a photo as it is stored, ours is upright.
  const auto place = [&](double x, double y) {
    const media::Spot s = media::storedAt(p.turn, {x, y});
    return o + u * s.x + v * (1 - s.y);
  };
  geom2d::Vec2 at = place(0, 1), along = place(1, 1) - at;
  const geom2d::Vec2 up = place(0, 0) - at;
  if (geom2d::cross(along, up) < 0) {
    at = place(1, 1);
    along = along * -1;
  }
  const double w = geom2d::norm(along), h = geom2d::norm(up);
  if (!(w > 1e-6 && h > 1e-6 && w < doc::kMaxLength && h < doc::kMaxLength && std::abs(at.x) < doc::kMaxLength && std::abs(at.y) < doc::kMaxLength)) return false;
  e.props["media"] = p.id;
  e.props["position"] = Point{at.x, at.y};
  e.props["width"] = w;
  e.props["height"] = h;
  e.props["rotation"] = geom2d::angleOf(along) / doc::kDegToRad;
  e.props["opacity"] = 1 - std::clamp(std::strtod(groupValue(r, 283).c_str(), nullptr), 0.0, 100.0) / 100;
  return true;
}

DxfImport importDrawing(std::string_view bytes, bool dwg, const std::filesystem::path* folder = nullptr) {
  if (bytes.size() > kMaxDxfBytes) {
    throw Error(ErrorKind::Format, dwg ? "the DWG file is too large" : "the DXF file is too large");
  }
  const dxf::Tokens tokens = dwg ? dxf::Tokens{} : dxf::tokenize(bytes);
  DxfImport out;
  DxfReport& rep = out.report;
  rep.version = tokens.version.empty() ? "AC1009" : tokens.version;

  Reader rd(tokens, rep, dwg);
  if (dwg) {
    DRW::Version v = DRW::UNKNOWNV;
    dwgRW rw("");
    rw.setReadVersionObserver([](DRW::Version x, void* c) { *static_cast<DRW::Version*>(c) = x; }, &v);
    const bool ok = rw.readBuffer(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), &rd, true);
    if (!ok) {
      throw Error(ErrorKind::Format, v == DRW::UNKNOWNV
                                         ? std::string("not a DWG file, or a DWG version libdxfrw can't read")
                                         : "this DWG file (" + versionName(v) + ") couldn't be read (libdxfrw error " +
                                               std::to_string(static_cast<int>(rw.getError())) + ")");
    }
    rep.version = versionName(v);
  } else {
    dxfRW rw("");
    const std::string content(bytes);
    if (!rw.readBuffer(&rd, true, content)) {
      throw Error(ErrorKind::Format,
                  "not a readable DXF file (libdxfrw error " + std::to_string(static_cast<int>(rw.getError())) + ")");
    }
  }
  const bool r12 = rep.version < "AC1012";

  // ---- entities, in file order
  std::vector<Entity> ents;
  EntityId next = doc::kDefaultLayer + 1;
  Entity docE = blank("document");
  docE.id = doc::kDocumentEntity;
  docE.name = "Untitled";
  docE.props["units"] = rd.units;
  docE.props["ltscale"] = std::clamp(rd.ltscale, 1e-6, 1e6);
  if (rd.haveDimVars) {
    const double s = rd.dimscale * rd.f;
    auto len = [&](double x, double lo) { return std::clamp(x * s, lo, doc::kMaxLength); };
    docE.props["dim_text_height"] = len(rd.dimtxt, 1e-6);
    docE.props["dim_arrow_size"] = len(rd.dimasz, 1e-6);
    docE.props["dim_ext_offset"] = len(rd.dimexo, 0);
    docE.props["dim_ext_beyond"] = len(rd.dimexe, 0);
    docE.props["dim_text_gap"] = len(rd.dimgap, 0);
  }
  docE.props["dim_precision"] = int64_t{rd.dimdec};
  if (rd.dimtsz > 0) {
    docE.props["dim_tip"] = std::string("tick");
    docE.props["dim_arrow_size"] = std::clamp(rd.dimtsz * kTickSize * rd.dimscale * rd.f, 1e-6, doc::kMaxLength);
  }
  docE.props["dim_rounding"] = std::min(rd.dimrnd * rd.f, doc::kMaxLength);
  docE.props["dim_factor"] = std::clamp(rd.dimlfac, 1e-6, 1e6);
  docE.props["dim_suffix"] = Reader::suffixOf(rd.dimpost);
  docE.props["dim_font"] = rd.fontOf(rd.dimtxsty);

  // Layers by name; "0" is the document's default layer.
  std::map<std::string, EntityId> layerIds{{"0", doc::kDefaultLayer}};
  Entity layer0 = blank("layer");
  layer0.id = doc::kDefaultLayer;
  layer0.name = "0";
  layer0.props["colour"] = doc::Colour{0xFFFFFFFF};  // DXF's default for layer 0 is ACI 7
  std::vector<Entity> layerEnts;
  auto layerProps = [](Entity& l, const LayerDef& d) {
    l.props["colour"] = doc::Colour{d.rgba};
    l.props["visible"] = d.visible;
    l.props["locked"] = d.locked;
    l.props["linetype"] = d.linetype;
    l.props["lineweight"] = d.lineweight;
  };
  for (const auto& d : rd.layers) {
    if (d.name == "0") {
      layerProps(layer0, d);
      continue;
    }
    if (layerIds.count(d.name) || d.name.size() > 255) continue;
    Entity l = blank("layer");
    l.id = next++;
    l.name = d.name;
    layerProps(l, d);
    layerIds.emplace(d.name, l.id);
    layerEnts.push_back(std::move(l));
  }
  auto layerOf = [&](const std::string& name) -> EntityId {
    const std::string n = name.empty() || name.size() > 255 ? "0" : name;
    auto it = layerIds.find(n);
    if (it != layerIds.end()) return it->second;
    Entity l = blank("layer");  // used but not in the layer table: DXF allows it
    l.id = next++;
    l.name = n;
    l.props["colour"] = doc::Colour{0xFFFFFFFF};
    layerIds.emplace(n, l.id);
    layerEnts.push_back(std::move(l));
    return layerEnts.back().id;
  };
  // Dimension styles that look different from the drawing's own settings.
  rd.finishDimStyles();
  std::map<std::string, EntityId> styleIds;  // by name in capitals
  std::vector<Entity> styleEnts;
  {
    std::set<std::string> used;
    for (const auto& p : rd.pending) {
      if (!p.style.empty()) used.insert(upper(p.style));
    }
    if (!rd.haveDimVars) {  // DWG, or no header: what "Standard" says is the drawing's own look
      for (const auto& d : rd.dimStyles) {
        if (upper(d.name) != "STANDARD") continue;
        for (const auto& [k, v] : d.props) docE.props[k] = v;
      }
    }
    for (const auto& d : rd.dimStyles) {
      const std::string key = upper(d.name);
      if (styleIds.count(key) || (!used.count(key) && (key == "STANDARD" || key == "ANNOTATIVE"))) continue;
      const bool same = std::all_of(d.props.begin(), d.props.end(), [&](const auto& kv) {
        const doc::Value& own = docE.props.at(kv.first);
        const double *a = std::get_if<double>(&kv.second), *b = std::get_if<double>(&own);
        return a && b ? std::fabs(*a - *b) <= 1e-6 * std::max(1.0, std::fabs(*a)) : kv.second == own;
      });
      if (same) continue;
      Entity s = blank("dim_style");
      s.id = next++;
      s.name = d.name;
      for (const auto& [k, v] : d.props) s.props[k] = v;
      styleIds.emplace(key, s.id);
      styleEnts.push_back(std::move(s));
    }
  }
  if (!rd.clayer.empty()) docE.props["current_layer"] = Ref{layerOf(rd.clayer)};

  // Custom line types: their definitions are kept as dxf_raw table records.
  std::vector<Entity> rawTables;
  for (const auto& t : rd.ltypes) {
    double total = 0;
    for (double x : t.pattern) total += std::fabs(x);
    std::vector<dxf::Group> g{{2, t.name}, {70, "0"}, {3, t.desc}, {72, "65"},
                              {73, std::to_string(t.pattern.size())}, {40, std::to_string(total)}};
    for (double x : t.pattern) {
      char buf[40];
      std::snprintf(buf, sizeof buf, "%.17g", x);
      g.push_back({49, buf});
      g.push_back({74, "0"});
    }
    Entity r = blank("dxf_raw");
    r.name = t.name;
    r.props["section"] = std::string("TABLES");
    r.props["record"] = std::string("LTYPE");
    r.props["data"] = "999\n" + dxf::rawHeader({rep.version, 1.0}) + "\n" + dxf::serialize(g);
    rawTables.push_back(std::move(r));
  }

  // Blocks, except model space and the graphics of converted dimensions. Paper space layouts
  // are blocks named *Paper_Space...
  for (const auto& r : tokens.records) {
    if (r.section == "ENTITIES" && isPaperSpace(r)) {
      rd.paperBlock();
      break;
    }
  }
  // DWG names no dimension's block: a dimension's graphics are the anonymous *D blocks no insert uses.
  if (dwg) {
    std::set<std::string> inserted;
    for (const auto& p : rd.pending) {
      if (p.e.type == "insert") inserted.insert(p.e.name);
    }
    for (const auto& b : rd.blocks) {
      const bool dimGraphics = dxf::istartsWith(b.name, "*D") && b.name.size() > 2 &&
                               b.name.find_first_not_of("0123456789", 2) == std::string::npos;
      if (dimGraphics && !inserted.count(b.name)) rd.dimBlocks.insert(b.name);
    }
  }
  std::map<std::string, EntityId> blockIds;
  std::set<EntityId> paperIds;
  EntityId paperId = doc::kNoEntity;
  std::vector<Entity> blockEnts;
  for (const auto& b : rd.blocks) {
    if (rd.dimBlocks.count(b.name) || blockIds.count(b.name) || b.name.empty() || b.name.size() > 255) continue;
    Entity e = blank("block");
    e.id = next++;
    e.name = b.name;
    e.props["base"] = b.base;
    blockIds.emplace(b.name, e.id);
    if (dxf::istartsWith(b.name, "*PAPER_SPACE")) paperIds.insert(e.id);
    if (dxf::iequals(b.name, "*Paper_Space") && !paperId) paperId = e.id;
    blockEnts.push_back(std::move(e));
  }

  // Converted entities and kept records, in file order.
  struct Item {
    size_t order, seq;
    Entity e;
    uint32_t handle = 0;
    const dxf::Record* raw = nullptr;  // kept records: their data is made once ids are known
  };
  std::vector<Item> items;
  std::map<std::string, std::vector<Entity>> fields;  // by block
  for (const auto& p : rd.pending) {
    if (p.e.type == "field") fields[p.block].push_back(p.e);
  }
  for (auto& p : rd.pending) {
    if (!p.block.empty() && !blockIds.count(p.block)) continue;  // a skipped block's content
    Entity& e = p.e;
    if (e.type == "insert") {
      auto it = blockIds.find(e.name);
      if (it == blockIds.end()) {
        rep.leftOut["INSERT of a missing block"]++;
        continue;
      }
      e.props["block"] = Ref{it->second};
      const auto def = std::find_if(rd.blocks.begin(), rd.blocks.end(), [&](const auto& b) { return b.name == e.name; });
      if (const auto f = fields.find(e.name); f != fields.end() && def != rd.blocks.end()) fillFields(e, def->base, f->second, p.attributes);
      e.name.clear();
      // Attributes the block has no field for, or that were moved, become text.
      for (auto& a : p.attributes) {
        a.text.props["layer"] = Ref{layerOf(a.layer)};
        a.text.props["owner"] = Ref{p.block.empty() ? doc::kNoEntity : blockIds.at(p.block)};
        items.push_back({p.order, p.seq + 1, std::move(a.text), 0, nullptr});
        ++rd.attribTexts_;
      }
    }
    if (const auto it = styleIds.find(upper(p.style)); !p.style.empty() && it != styleIds.end()) e.props["style"] = Ref{it->second};
    e.props["layer"] = Ref{layerOf(p.layer)};
    e.props["owner"] = Ref{p.block.empty() ? doc::kNoEntity : blockIds.at(p.block)};
    items.push_back({p.order, p.seq, std::move(e), p.handle, nullptr});
  }

  const auto pictures = folder && !r12 ? picturesOf(tokens.records, *folder) : std::map<uint32_t, media::PicturePtr>();
  const dxf::RawOrigin origin{rep.version, rd.f};
  const std::string rawHead = "999\n" + dxf::rawHeader(origin) + "\n";
  std::set<uint32_t> keptRaw;  // handles of kept records that references can point to
  size_t rawSeq = 0;
  for (size_t i = 0; i < tokens.records.size(); ++i) {
    const dxf::Record& r = tokens.records[i];
    if (r.section != "BLOCKS" && r.section != "ENTITIES") continue;
    if (r.type == "BLOCK" || r.type == "ENDBLK") continue;
    if (dxf::istartsWith(r.block, "*MODEL_SPACE")) continue;
    if (!r.block.empty() && rd.dimBlocks.count(r.block)) continue;  // a converted dimension's graphics
    if (r.handle && rd.consumed.count(r.handle)) continue;
    const bool failed = r.handle && rd.failedHandles.count(r.handle);
    if (!failed) {
      // Modelled types without a handle (R12) were converted, or reported by the reader.
      static const std::set<std::string, std::less<>> kModelled{
          "POINT", "LINE", "CIRCLE", "ARC", "ELLIPSE", "LWPOLYLINE", "POLYLINE", "SPLINE", "TEXT", "MTEXT", "INSERT"};
      if (kModelled.count(r.type) && !r.handle) continue;
      if (r.type == "DIMENSION" && !r.handle) continue;
    }
    if (r.type == "VERTEX" || r.type == "SEQEND" || r.type == "ATTRIB" || needsUnkeptData(r)) {
      rep.leftOut[r.type]++;
      continue;
    }
    if (!r.block.empty() && !blockIds.count(r.block)) {
      rep.leftOut[r.type]++;
      continue;
    }
    if (r.type == "IMAGE" && !pictures.empty()) {
      if (Entity e = blank("image"); placePicture(r, *pictures.at(dxf::parseHandle(dxf::trimmed(groupValue(r, 340)))), rd.f, e)) {
        e.props["layer"] = Ref{layerOf(groupValue(r, 8))};
        e.props["owner"] = Ref{!r.block.empty() ? blockIds.at(r.block) : isPaperSpace(r) ? paperId : doc::kNoEntity};
        items.push_back({i, SIZE_MAX / 2 + rawSeq++, std::move(e), r.handle, nullptr});
        continue;
      }
      rep.leftOut[r.type]++;
      continue;
    }
    Entity e = blank("dxf_raw");
    e.props["section"] = std::string(r.block.empty() ? "ENTITIES" : "BLOCKS");
    e.props["record"] = r.type.substr(0, 255);
    e.props["handle"] = r.handle ? dxf::hexHandle(r.handle) : std::string();
    e.props["layer"] = Ref{layerOf(groupValue(r, 8))};
    e.props["owner"] = Ref{!r.block.empty() ? blockIds.at(r.block) : isPaperSpace(r) ? paperId : doc::kNoEntity};
    if (r.handle) keptRaw.insert(r.handle);
    items.push_back({i, SIZE_MAX / 2 + rawSeq++, std::move(e), r.handle, &r});
  }

  // OBJECTS: the named-object dictionary, what it holds (layouts, styles, images...) and what
  // kept records point to. The group dictionary's GROUP objects are kept by name: export writes
  // them with their members. Indexes are left out: readers rebuild them.
  std::unordered_map<uint32_t, size_t> objectAt;
  uint32_t root = 0, groupDict = 0;
  for (size_t i = 0; i < tokens.records.size(); ++i) {
    const dxf::Record& r = tokens.records[i];
    if (r.section != "OBJECTS" || !r.handle) continue;
    if (objectAt.empty() && r.type == "DICTIONARY") root = r.handle;
    objectAt.emplace(r.handle, i);
  }
  auto entries = [&](uint32_t dict, auto&& f) {
    auto it = objectAt.find(dict);
    if (it == objectAt.end()) return;
    std::string name;
    for (const auto& g : tokens.records[it->second].groups) {
      if (g.code == 3) name = g.value;
      if ((g.code == 350 || g.code == 360) && !name.empty()) {
        if (uint32_t h = dxf::parseHandle(dxf::trimmed(g.value))) f(name, h);
        name.clear();
      }
    }
  };
  std::vector<uint32_t> queue;
  std::map<uint32_t, std::string> groupNames;
  entries(root, [&](const std::string& name, uint32_t h) {
    if (name == "ACAD_GROUP") {
      groupDict = h;
    } else if (name != "ACAD_IMAGE_DICT" || pictures.empty()) {
      queue.push_back(h);
    }
  });
  // A group whose objects were all converted becomes ours; any other is kept.
  struct GroupDef {
    std::string name;
    std::vector<uint32_t> members;
  };
  std::vector<GroupDef> ownGroups;
  std::set<uint32_t> converted, grouped;
  for (const auto& it : items) {
    if (!it.raw && it.handle) converted.insert(it.handle);
  }
  const auto takeGroup = [&](const std::string& name, const std::vector<uint32_t>& members) {
    const std::set<uint32_t> all(members.begin(), members.end());
    if (all.size() < 2 || all.size() != members.size() || all.size() > 100'000 || name.size() > 255) return false;
    if (!std::all_of(all.begin(), all.end(), [&](uint32_t h) { return converted.count(h) && !grouped.count(h); })) return false;
    grouped.insert(all.begin(), all.end());
    ownGroups.push_back({name.starts_with('*') ? std::string() : name, members});
    return true;
  };
  entries(groupDict, [&](const std::string& name, uint32_t h) {
    if (const auto it = objectAt.find(h); it != objectAt.end() && tokens.records[it->second].type == "GROUP") {
      std::vector<uint32_t> members;
      for (const auto& g : tokens.records[it->second].groups) {
        if (g.code == 340) members.push_back(dxf::parseHandle(dxf::trimmed(g.value)));
      }
      if (takeGroup(name, members)) return;
    }
    groupNames.emplace(h, name);
    queue.push_back(h);
  });
  for (const DRW_Group& g : rd.dwgGroups) takeGroup(dxf::validUtf8(g.name), g.m_entityHandles);
  for (const auto& it : items) {
    if (it.raw) forEachForwardRef(*it.raw, [&](uint32_t h) { queue.push_back(h); });
  }
  std::set<uint32_t> reached{root};
  while (!queue.empty()) {
    const uint32_t h = queue.back();
    queue.pop_back();
    auto it = objectAt.find(h);
    if (it == objectAt.end() || h == groupDict || isIndex(tokens.records[it->second]) || !reached.insert(h).second) {
      continue;
    }
    forEachForwardRef(tokens.records[it->second], [&](uint32_t x) { queue.push_back(x); });
  }
  struct Kept {
    Entity e;
    const dxf::Record* raw;
  };
  std::vector<Kept> objects;
  for (const auto& [h, i] : objectAt) {
    (void)i;
    if (h != root && reached.count(h)) keptRaw.insert(h);
  }
  for (size_t i = 0; i < tokens.records.size(); ++i) {
    const dxf::Record& r = tokens.records[i];
    if (r.section != "OBJECTS" || !r.handle || !reached.count(r.handle) || objectAt.at(r.handle) != i) continue;
    Entity e = blank("dxf_raw");
    e.props["section"] = std::string("OBJECTS");
    e.props["record"] = r.type.substr(0, 255);
    e.props["handle"] = dxf::hexHandle(r.handle);
    e.props["layer"] = Ref{doc::kDefaultLayer};
    if (auto g = groupNames.find(r.handle); g != groupNames.end()) e.name = g->second.substr(0, 255);
    objects.push_back({std::move(e), &r});
  }
  // CLASSES (custom record types) and text styles, which kept records use.
  if (!r12) {
    for (const auto& r : tokens.records) {
      if (!((r.section == "CLASSES" && r.type == "CLASS") || (r.section == "TABLES" && r.type == "STYLE"))) continue;
      if (r.name.empty() || r.name.size() > 255) continue;
      Entity e = blank("dxf_raw");
      e.name = r.name;
      e.props["section"] = r.section;
      e.props["record"] = r.type;
      e.props["layer"] = Ref{doc::kDefaultLayer};
      objects.push_back({std::move(e), &r});
    }
  }

  std::stable_sort(items.begin(), items.end(),
                   [](const Item& a, const Item& b) { return a.order != b.order ? a.order < b.order : a.seq < b.seq; });
  for (auto& r : rawTables) r.id = next++;
  std::unordered_map<uint32_t, EntityId> entityIds;  // converted entities by their DXF handle
  for (auto& it : items) {
    it.e.id = next++;
    if (!it.raw && it.handle) entityIds.emplace(it.handle, it.e.id);
  }
  for (auto& o : objects) o.e.id = next++;

  // What kept data stores for a reference (dxf_common.h): the handle of another kept record,
  // or the entity it became.
  std::unordered_map<uint32_t, std::pair<std::string, std::string>> tableOf;  // handle -> (table, name)
  for (const auto& r : tokens.records) {
    if (r.section == "TABLES" && r.handle && r.type != "TABLE") tableOf.emplace(r.handle, std::pair{r.type, r.name});
  }
  size_t cleared = 0;
  auto ref = [&](const std::string& v) -> std::string {
    const uint32_t h = dxf::parseHandle(v);
    if (!h) return "0";
    if (h == root) return dxf::kRefRoot;
    if (h == groupDict) return dxf::kRefGroups;
    if (keptRaw.count(h)) return dxf::hexHandle(h);
    if (auto it = entityIds.find(h); it != entityIds.end()) return dxf::entityRef(it->second);
    if (auto it = tableOf.find(h); it != tableOf.end()) {
      const auto& [table, name] = it->second;
      if (table == "LAYER") {
        if (auto l = layerIds.find(name); l != layerIds.end()) return dxf::entityRef(l->second);
      } else if (table == "BLOCK_RECORD") {
        if (dxf::istartsWith(name, "*MODEL_SPACE")) return dxf::kRefModelSpace;
        if (auto b = blockIds.find(name); b != blockIds.end()) return dxf::entityRef(b->second);
      } else if (table == "STYLE") {
        return dxf::kRefStyle + name;
      } else if (table == "LTYPE") {
        return dxf::kRefLineType + name;
      } else if (table == "VPORT" || table == "VIEW" || table == "UCS") {
        return "0";  // view settings, which aren't kept: not worth a note
      }
    }
    ++cleared;
    return "0";
  };
  auto dataOf = [&](Entity& e, const dxf::Record& r) {
    std::string data = rawHead + dxf::serialize(rawGroups(r, ref));
    if (data.size() > doc::kMaxStringBytes) {
      rep.leftOut[r.type]++;
      return false;
    }
    e.props["data"] = std::move(data);
    return true;
  };

  std::vector<Entity> itemEnts;
  size_t paper = 0;
  for (auto& it : items) {
    const bool inPaper = paperIds.count(std::get<Ref>(it.e.props.at("owner")).id) > 0;
    if (it.raw) {
      if (!dataOf(it.e, *it.raw)) continue;
      if (inPaper) {
        ++paper;
      } else {
        rep.kept[it.raw->type]++;
      }
    } else {
      ++rep.converted;
      if (inPaper) ++paper;
    }
    itemEnts.push_back(std::move(it.e));
  }
  rep.converted -= std::min(rep.converted, paper);
  if (paper) rep.kept["paper space (layouts)"] += paper;
  std::vector<Entity> objectEnts;
  size_t supporting = 0;
  for (auto& o : objects) {
    if (!dataOf(o.e, *o.raw)) continue;
    if (o.raw->section == "OBJECTS") ++supporting;
    objectEnts.push_back(std::move(o.e));
  }
  for (const auto& [type, n] : rd.failed) rep.leftOut[type] += n;
  if (supporting) {
    rep.notes.push_back(dxf::counted(supporting, "supporting record (a layout, style, dictionary...) is",
                                     "supporting records (layouts, styles, dictionaries...) are") +
                        " kept for DXF export.");
  }
  if (cleared) {
    rep.notes.push_back(dxf::counted(cleared, "reference to data that wasn't imported was", "references to data that wasn't imported were") +
                        " cleared.");
  }
  if (rd.flattened()) rep.notes.push_back(dxf::counted(rd.flattened(), "3D polyline was", "3D polylines were") + " flattened onto the XY plane.");
  if (rd.attribTexts_) rep.notes.push_back(dxf::counted(rd.attribTexts_, "block attribute value", "block attribute values") + " became text.");
  if (r12 && !rep.kept.empty()) rep.notes.push_back("R12 data that isn't shown is kept only for R12 export.");

  ents.push_back(std::move(docE));
  ents.push_back(std::move(layer0));
  for (auto& l : layerEnts) ents.push_back(std::move(l));
  for (auto& s : styleEnts) ents.push_back(std::move(s));
  for (auto& r : rawTables) ents.push_back(std::move(r));
  std::set<EntityId> owners;
  for (const auto& e : itemEnts) owners.insert(std::get<Ref>(e.props.at("owner")).id);
  for (auto& b : blockEnts) {
    // A DWG file always has a paper space layout: an empty one isn't worth a block.
    if (dwg && paperIds.count(b.id) && !owners.count(b.id)) continue;
    ents.push_back(std::move(b));
  }
  for (auto& e : itemEnts) ents.push_back(std::move(e));
  for (auto& e : objectEnts) ents.push_back(std::move(e));
  for (const GroupDef& g : ownGroups) {
    Entity e = blank("group");
    e.id = next++;
    e.name = g.name;
    doc::Refs members;
    for (uint32_t h : g.members) members.push_back(entityIds.at(h));
    e.props["members"] = std::move(members);
    ents.push_back(std::move(e));
  }
  out.document = doc::Document::fromEntities(std::move(ents), next);
  for (const auto& [_, picture] : pictures) out.document->addPicture(picture);
  return out;
}

}  // namespace

DxfImport importDxf(std::string_view bytes) { return importDrawing(bytes, false); }
DxfImport importDwg(std::string_view bytes) { return importDrawing(bytes, true); }

DxfImport importDxfFile(const std::string& path) {
  const std::vector<uint8_t> bytes = readFile(path, kMaxDxfBytes);
  const std::filesystem::path folder = dxf::pathOf(path).parent_path();
  return importDrawing(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), false, &folder);
}

DxfImport importDwgFile(const std::string& path) {
  const std::vector<uint8_t> bytes = readFile(path, kMaxDxfBytes);
  return importDwg(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

}  // namespace aiocad::io
