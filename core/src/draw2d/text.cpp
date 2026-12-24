// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw2d/text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <tuple>

#include <SheenBidi/SheenBidi.h>
#include <hb-ot.h>
#include <hb.h>

#include "error.h"
#include "media/picture.h"

namespace aiocad::draw2d {

using geom2d::Vec2;

namespace embedded {
struct Outline {
  const char* name;
  const unsigned char* data;
  std::size_t size;
};
extern const Outline k_outlines[];
extern const std::size_t k_outlines_count;
}  // namespace embedded

namespace {

constexpr double kCap = StrokeFont::kCapHeight;
constexpr double kNotoCap = 0.714;           // of the em, of Noto Sans: all its scripts keep its scale
constexpr size_t kMostPoints = 100'000;      // of one letter's outline
constexpr size_t kMostKept = 20'000;         // letters, before the store starts afresh

template <class T, void (*Destroy)(T*)>
struct Free {
  void operator()(T* p) const { Destroy(p); }
};
using Blob = std::unique_ptr<hb_blob_t, Free<hb_blob_t, hb_blob_destroy>>;
using FaceP = std::unique_ptr<hb_face_t, Free<hb_face_t, hb_face_destroy>>;
using FontP = std::unique_ptr<hb_font_t, Free<hb_font_t, hb_font_destroy>>;
using BufferP = std::unique_ptr<hb_buffer_t, Free<hb_buffer_t, hb_buffer_destroy>>;

// An outline font. HarfBuzz checks the tables of a file as it reads them.
class Face {
 public:
  Face(std::string_view bytes, bool ours, media::FilePtr keep) : keep_(std::move(keep)) {
    const Blob blob(hb_blob_create(bytes.data(), static_cast<unsigned>(bytes.size()), HB_MEMORY_MODE_READONLY, nullptr, nullptr));
    if (hb_face_count(blob.get()) == 0) return;
    face_.reset(hb_face_create(blob.get(), 0));
    const unsigned em = hb_face_get_upem(face_.get());
    if (em < 16 || em > 16384 || hb_face_get_glyph_count(face_.get()) == 0) {
      face_.reset();
      return;
    }
    font_.reset(hb_font_create(face_.get()));
    // Whole units are too coarse to place letters by, in fonts with a small em.
    hb_font_set_scale(font_.get(), static_cast<int>(em * kSub), static_cast<int>(em * kSub));
    double cap = kNotoCap * em;
    if (!ours) {
      hb_position_t v = 0;
      if (hb_ot_metrics_get_position(font_.get(), HB_OT_METRICS_TAG_CAP_HEIGHT, &v)) cap = double(v) / kSub;
      if (!(cap > 0.3 * em && cap < 1.2 * em)) cap = 0.7 * em;
    }
    unit_ = kCap / cap;
    hb_font_extents_t ext{};
    if (hb_font_get_h_extents(font_.get(), &ext)) height_ = double(ext.ascender - ext.descender) / kSub * unit_;
    hb_font_make_immutable(font_.get());
  }

  explicit operator bool() const { return font_ != nullptr; }
  bool has(char32_t c) const {
    hb_codepoint_t g = 0;
    return hb_font_get_nominal_glyph(font_.get(), c, &g) != 0;
  }
  hb_font_t* font() const { return font_.get(); }
  hb_face_t* face() const { return face_.get(); }
  double unit() const { return unit_ / kSub; }  // of a HarfBuzz unit
  double height() const { return height_; }     // from the deepest descender to the highest ascender

  // A letter's areas, in HarfBuzz units.
  std::shared_ptr<const std::vector<Polygon>> glyph(hb_codepoint_t g, double tolerance) const;

  static constexpr int kSub = 16;

 private:
  media::FilePtr keep_;  // the bytes, if they aren't ours
  FaceP face_;
  FontP font_;
  double unit_ = 0, height_ = 0;
  // By letter and how finely its curves are cut.
  mutable std::mutex mutex_;
  mutable std::map<std::pair<hb_codepoint_t, int>, std::shared_ptr<const std::vector<Polygon>>> glyphs_;
};

struct Pen {
  std::vector<Stroke> rings;
  Vec2 at;
  double tol = 1;
  size_t points = 0;

  void add(Vec2 p) {
    if (++points > kMostPoints || rings.empty()) return;
    rings.back().push_back(p);
    at = p;
  }
  // Even steps: letters have short curves.
  template <class F>
  void curve(double bend, F&& f) {
    const int n = std::clamp(static_cast<int>(std::ceil(std::sqrt(bend / tol))), 1, 64);
    for (int i = 1; i <= n; ++i) add(f(double(i) / n));
  }
};

hb_draw_funcs_t* penFuncs() {
  static hb_draw_funcs_t* const funcs = [] {
    hb_draw_funcs_t* f = hb_draw_funcs_create();
    hb_draw_funcs_set_move_to_func(f, [](hb_draw_funcs_t*, void* d, hb_draw_state_t*, float x, float y, void*) {
      Pen& p = *static_cast<Pen*>(d);
      p.rings.emplace_back();
      p.add({x, y});
    }, nullptr, nullptr);
    hb_draw_funcs_set_line_to_func(f, [](hb_draw_funcs_t*, void* d, hb_draw_state_t*, float x, float y, void*) {
      static_cast<Pen*>(d)->add({x, y});
    }, nullptr, nullptr);
    hb_draw_funcs_set_quadratic_to_func(f, [](hb_draw_funcs_t*, void* d, hb_draw_state_t*, float cx, float cy, float x, float y, void*) {
      Pen& p = *static_cast<Pen*>(d);
      const Vec2 a = p.at, c{cx, cy}, b{x, y};
      p.curve(geom2d::norm(a - c * 2 + b) / 4, [=](double t) { return a * ((1 - t) * (1 - t)) + c * (2 * t * (1 - t)) + b * (t * t); });
    }, nullptr, nullptr);
    hb_draw_funcs_set_cubic_to_func(f, [](hb_draw_funcs_t*, void* d, hb_draw_state_t*, float cx, float cy, float ex, float ey, float x, float y,
                                          void*) {
      Pen& p = *static_cast<Pen*>(d);
      const Vec2 a = p.at, c{cx, cy}, e{ex, ey}, b{x, y};
      const double bend = std::max(geom2d::norm(a - c * 2 + e), geom2d::norm(c - e * 2 + b)) * 0.75;
      p.curve(bend, [=](double t) {
        const double u = 1 - t;
        return a * (u * u * u) + c * (3 * u * u * t) + e * (3 * u * t * t) + b * (t * t * t);
      });
    }, nullptr, nullptr);
    hb_draw_funcs_make_immutable(f);
    return f;
  }();
  return funcs;
}

std::shared_ptr<const std::vector<Polygon>> Face::glyph(hb_codepoint_t g, double tolerance) const {
  // Steps of four: a letter is worked out a few times at most, however one zooms.
  const double em = double(hb_face_get_upem(face_.get())) * kSub;
  const int step = std::clamp(static_cast<int>(std::ceil(std::log2(em / std::max(tolerance, em * 1e-5)) / 2)), 2, 8);
  const std::pair key{g, step};
  {
    const std::lock_guard lock(mutex_);
    if (const auto it = glyphs_.find(key); it != glyphs_.end()) return it->second;
  }
  Pen pen;
  pen.tol = em / std::pow(4.0, step);
  hb_font_draw_glyph(font_.get(), g, penFuncs(), &pen);
  auto made = std::make_shared<std::vector<Polygon>>();
  // Parts of a letter may overlap: what any of them covers is filled.
  if (pen.points <= kMostPoints) *made = woundPolygons(pen.rings, em / 1e5);
  const std::lock_guard lock(mutex_);
  if (glyphs_.size() >= kMostKept) glyphs_.clear();
  return glyphs_.emplace(key, std::move(made)).first->second;
}

struct Bundled {
  std::string_view name;
  Face face;
};

// The outline fonts that come with the app: Noto Sans first, then its other scripts.
const std::vector<std::unique_ptr<Bundled>>& bundled() {
  static const auto all = [] {
    std::vector<std::unique_ptr<Bundled>> v;
    for (size_t i = 0; i < embedded::k_outlines_count; ++i) {
      const auto& o = embedded::k_outlines[i];
      v.push_back(std::unique_ptr<Bundled>(new Bundled{o.name, Face({reinterpret_cast<const char*>(o.data), o.size}, true, nullptr)}));
    }
    return v;
  }();
  return all;
}

// A font of a document, as long as a document has it.
std::shared_ptr<const Face> ofDocument(std::string_view id) {
  static std::mutex mutex;
  static std::map<std::string, std::shared_ptr<const Face>, std::less<>> faces;
  const std::lock_guard lock(mutex);
  if (const auto it = faces.find(id); it != faces.end()) return it->second;
  const media::FilePtr file = media::findFile(std::string(id));
  if (!file) return nullptr;
  auto face = std::make_shared<const Face>(file->bytes, false, file);
  if (!*face) face.reset();  // damaged: not looked at again
  if (faces.size() >= 16) faces.clear();
  return faces.emplace(std::string(id), std::move(face)).first->second;
}

// The font a text asks for, and what its letters may come from.
class Fonts {
 public:
  explicit Fonts(std::string_view name) {
    if (name.size() == 64) own_ = ofDocument(name);
    if (own_) {
      chosen_ = own_.get();
    } else if (name.size() == 64 || name.starts_with("sans")) {
      for (const auto& b : bundled()) {
        if (b->name == (name == "sans-bold" ? "sans-bold" : "sans")) chosen_ = &b->face;
      }
    }
    if (!chosen_) stroke_ = &StrokeFont::named(name);
  }

  const StrokeFont* stroke() const { return stroke_; }

  // What draws a letter: an outline font, or null for the stroke font.
  struct Source {
    const Face* face = nullptr;
    const StrokeFont* stroke = nullptr;
    bool operator==(const Source&) const = default;
  };
  Source of(char32_t c) const {
    if (stroke_ && (c == U' ' || stroke_->has(c))) return {nullptr, stroke_};
    if (chosen_ && chosen_->has(c)) return {chosen_, nullptr};
    for (const auto& b : bundled()) {
      if (b->face && b->face.has(c)) return {&b->face, nullptr};
    }
    if (!stroke_ && StrokeFont::named("standard").has(c)) return {nullptr, &StrokeFont::named("standard")};
    return {chosen_, stroke_};  // nothing has it: a question mark, or the font's own sign for that
  }
  bool has(const Source& s, char32_t c) const { return s.face ? s.face->has(c) : c == U' ' || s.stroke->has(c); }

 private:
  std::shared_ptr<const Face> own_;
  const Face* chosen_ = nullptr;
  const StrokeFont* stroke_ = nullptr;
};

bool simple(const StrokeFont& f, std::u32string_view line) {
  return std::all_of(line.begin(), line.end(), [&](char32_t c) { return c < 0x590 && (c == U' ' || f.has(c)); });
}

// Letters that go with the ones before them rather than choosing a font.
bool follows(char32_t c) {
  if (c == U' ' || c == 0xA0 || c == 0x200C || c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F)) return true;
  switch (hb_unicode_general_category(hb_unicode_funcs_get_default(), c)) {
    case HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK: return true;
    default: return false;
  }
}

struct Piece {
  size_t from = 0, count = 0;
  Fonts::Source source;
  hb_script_t script = HB_SCRIPT_COMMON;
};

// A run of one direction, cut where the font or the script changes; in the order it is stored.
std::vector<Piece> piecesOf(const Fonts& fonts, std::u32string_view line, size_t from, size_t count) {
  std::vector<Piece> out;
  for (size_t i = from; i < from + count; ++i) {
    const char32_t c = line[i];
    hb_script_t script = hb_unicode_script(hb_unicode_funcs_get_default(), c);
    const bool plain = script == HB_SCRIPT_COMMON || script == HB_SCRIPT_INHERITED;
    if (!out.empty()) {
      Piece& last = out.back();
      const bool stays = follows(c) && fonts.has(last.source, c);
      const Fonts::Source s = stays ? last.source : fonts.of(c);
      const bool same = plain || script == last.script || last.script == HB_SCRIPT_COMMON;
      if (s == last.source && (same || !s.face)) {
        if (!plain) last.script = script;
        ++last.count;
        continue;
      }
      out.push_back({i, 1, s, plain ? HB_SCRIPT_COMMON : script});
      continue;
    }
    out.push_back({i, 1, fonts.of(c), plain ? HB_SCRIPT_COMMON : script});
  }
  return out;
}

double strokePiece(const StrokeFont& f, std::u32string text, bool rtl, double x, double tol, Marks* out) {
  if (rtl) {
    std::reverse(text.begin(), text.end());
    for (char32_t& c : text) {
      if (const SBCodepoint m = SBCodepointGetMirror(c)) c = m;
    }
  }
  std::vector<Stroke> strokes;
  const double w = f.layoutLine(text, tol, out ? &strokes : nullptr);
  for (Stroke& s : strokes) {
    for (Vec2& p : s) p.x += x;
    out->strokes.push_back(std::move(s));
  }
  return w + (text.back() == U' ' ? 0 : f.letterSpacing());
}

double outlinePiece(const Piece& p, std::u32string_view line, bool rtl, double x, double tol, Marks* out) {
  const Face& face = *p.source.face;
  const BufferP buf(hb_buffer_create());
  static_assert(sizeof(char32_t) == sizeof(uint32_t));
  // The whole line, so that letters at the ends join with what is beside them.
  hb_buffer_add_utf32(buf.get(), reinterpret_cast<const uint32_t*>(line.data()), static_cast<int>(line.size()), static_cast<unsigned>(p.from),
                      static_cast<int>(p.count));
  hb_buffer_set_direction(buf.get(), rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
  hb_buffer_set_script(buf.get(), p.script == HB_SCRIPT_COMMON ? HB_SCRIPT_LATIN : p.script);
  hb_buffer_set_language(buf.get(), hb_language_from_string("en", -1));  // never the device's
  hb_shape(face.font(), buf.get(), nullptr, 0);
  unsigned n = 0;
  const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf.get(), &n);
  const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf.get(), &n);
  const double unit = face.unit();
  Vec2 at;
  std::vector<Polygon> areas;
  geom2d::Box2 so;
  bool overlap = false;
  for (unsigned i = 0; i < n; ++i) {
    if (out) {
      const auto letter = face.glyph(info[i].codepoint, tol / unit);
      const Vec2 on = at + Vec2{double(pos[i].x_offset), double(pos[i].y_offset)};
      geom2d::Box2 box;
      for (const Polygon& area : *letter) {
        Polygon moved = area;
        for (Stroke& r : moved) {
          for (Vec2& q : r) q = Vec2{x, 0} + (q + on) * unit;
        }
        for (Vec2 q : moved[0]) box.add(q);
        areas.push_back(std::move(moved));
      }
      overlap = overlap || (!so.empty() && !box.empty() && so.overlaps(box));
      so.add(box);
    }
    at = at + Vec2{double(pos[i].x_advance), double(pos[i].y_advance)};
  }
  // Joined letters and their signs are one area: overlaps would be drawn twice, or not at all.
  if (overlap) areas = unitePolygons(areas, 1e-4);
  if (out) std::move(areas.begin(), areas.end(), std::back_inserter(out->fills));
  const double w = at.x * unit;
  return std::isfinite(w) ? std::max(0.0, w) : 0;
}

}  // namespace

double layoutLine(std::string_view font, std::u32string_view given, double tol, Marks* out) {
  if (given.empty()) return 0;
  const Fonts fonts(font);
  if (const StrokeFont* s = fonts.stroke(); s && simple(*s, given)) return s->layoutLine(given, tol, out ? &out->strokes : nullptr);
  // Control characters take no room and would end the line for the reordering.
  std::u32string line;
  for (const char32_t c : given) {
    if (c >= 0x20 && c != 0x7F && c != 0x85 && c != 0x2028 && c != 0x2029 && c <= 0x10FFFF && (c < 0xD800 || c > 0xDFFF)) line += c;
  }
  if (line.empty()) return 0;
  double x = 0, spare = 0;  // the room a stroke font leaves after its last letter
  const auto run = [&](size_t from, size_t count, bool rtl) {
    std::vector<Piece> pieces = piecesOf(fonts, line, from, count);
    if (rtl) std::reverse(pieces.begin(), pieces.end());
    for (const Piece& p : pieces) {
      if (p.source.face) {
        x += outlinePiece(p, line, rtl, x, tol, out);
        spare = 0;
      } else {
        x += strokePiece(*p.source.stroke, line.substr(p.from, p.count), rtl, x, tol, out);
        spare = line[p.from + p.count - 1] == U' ' ? 0 : p.source.stroke->letterSpacing();
      }
    }
  };
  const SBCodepointSequence text{SBStringEncodingUTF32, line.data(), line.size()};
  SBAlgorithmRef bidi = SBAlgorithmCreate(&text);
  SBParagraphRef paragraph = bidi ? SBAlgorithmCreateParagraph(bidi, 0, line.size(), SBLevelDefaultLTR) : nullptr;
  SBLineRef ordered = paragraph ? SBParagraphCreateLine(paragraph, 0, SBParagraphGetLength(paragraph)) : nullptr;
  if (ordered && SBParagraphGetLength(paragraph) == line.size()) {
    const SBRun* runs = SBLineGetRunsPtr(ordered);
    for (SBUInteger i = 0; i < SBLineGetRunCount(ordered); ++i) run(runs[i].offset, runs[i].length, (runs[i].level & 1) != 0);
  } else {
    run(0, line.size(), false);
  }
  if (ordered) SBLineRelease(ordered);
  if (paragraph) SBParagraphRelease(paragraph);
  if (bidi) SBAlgorithmRelease(bidi);
  return std::max(0.0, x - spare);
}

double lineSpacing(std::string_view font, const std::vector<std::u32string>& lines) {
  const Fonts fonts(font);
  double most = fonts.stroke() ? fonts.stroke()->lineSpacing() : kCap * 5 / 3;
  if (lines.size() < 2) return most;
  // Scripts with signs above and below their letters need more room.
  for (const auto& line : lines) {
    for (const char32_t c : line) {
      if (c < 0x590) continue;
      if (const Face* f = fonts.of(c).face) most = std::max(most, std::min(f->height(), kCap * 2.2));
    }
  }
  return most;
}

bool isOutlineFont(std::string_view font) { return Fonts(font).stroke() == nullptr; }

bool inStrokes(std::string_view utf8) {
  const StrokeFont& f = StrokeFont::named("standard");
  for (const char32_t c : utf32(utf8)) {
    if (c > U' ' && !f.has(c)) return false;
  }
  return true;
}

std::string readFontName(std::string_view bytes) {
  const auto bad = [] { return Error(ErrorKind::Format, "this isn't a TrueType or OpenType font that can be read"); };
  if (bytes.size() < 12) throw bad();
  const std::string_view kind = bytes.substr(0, 4);
  if (kind != std::string_view("\0\1\0\0", 4) && kind != "OTTO" && kind != "true" && kind != "ttcf") throw bad();
  const Face face(bytes, false, nullptr);
  if (!face) throw bad();
  // It must draw something: a font of bitmaps doesn't.
  bool draws = false;
  const unsigned count = std::min(hb_face_get_glyph_count(face.face()), 2000u);
  for (unsigned g = 0; g < count && !draws; ++g) draws = !face.glyph(g, 1e9)->empty();
  if (!draws) throw Error(ErrorKind::Format, "this font has no outlines");
  std::array<char, 256> name{};
  unsigned room = name.size();
  hb_ot_name_get_utf8(face.face(), HB_OT_NAME_ID_FULL_NAME, HB_LANGUAGE_INVALID, &room, name.data());
  return name.data();
}

doc::EntityId addFont(doc::Document& d, std::string bytes, const std::string& file) {
  std::string name = readFontName(bytes);
  const media::FilePtr kept = media::keepFile(std::move(bytes));
  std::set<std::string> names;
  for (const doc::EntityId id : d.listPending("font")) {
    const doc::Entity e = *d.getPending(id);
    if (std::get<std::string>(e.props.at("media")) == kept->id) {
      d.addFile(kept);  // it may have been missing
      return id;
    }
    names.insert(e.name);
  }
  // What it calls itself, or its file.
  std::erase_if(name, [](char c) { return static_cast<unsigned char>(c) < 0x20; });
  if (name.empty()) name = file.substr(0, file.rfind('.'));
  if (name.empty()) name = "Font";
  const std::string first = name;
  for (int i = 2; names.count(name); ++i) name = first + " " + std::to_string(i);
  const doc::EntityId id = d.create("font", name);
  d.set(id, "media", d.addFile(kept));
  d.set(id, "file", file);
  return id;
}

}  // namespace aiocad::draw2d
