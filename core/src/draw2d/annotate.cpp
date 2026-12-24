// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw2d/annotate.h"

#include <algorithm>
#include <cmath>

#include "document/document.h"
#include "document/geometry.h"
#include "draw2d/drawing.h"
#include "draw2d/text.h"

namespace aiocad::draw2d {

using geom2d::Vec2;

namespace {

template <class T>
const T& prop(const doc::Entity& e, const char* name) {
  return std::get<T>(e.props.at(name));
}

// Text at most `width` wide (0: any): narrower letters where it is too long.
void squeeze(Marks& marks, const doc::Entity& text, double width) {
  if (!(width > 0)) return;
  const double is = textWidth(prop<std::string>(text, "text"), prop<double>(text, "height"), prop<std::string>(text, "font"));
  if (is <= width) return;
  const Vec2 at = doc::vec(prop<doc::Point>(text, "position"));
  const double rot = prop<double>(text, "rotation") * doc::kDegToRad;
  const auto m = geom2d::Affine::translate(-at)
                     .then(geom2d::Affine::rotate(-rot))
                     .then(geom2d::Affine::scale(width / is, 1))
                     .then(geom2d::Affine::rotate(rot))
                     .then(geom2d::Affine::translate(at));
  for (auto& s : marks.strokes) {
    for (auto& p : s) p = m.apply(p);
  }
  for (auto& f : marks.fills) {
    for (auto& r : f) {
      for (auto& p : r) p = m.apply(p);
    }
  }
}

bool numeric(const std::string& s) {
  bool digit = false;
  for (const char c : s) {
    if (c >= '0' && c <= '9') digit = true;
    else if (c != '.' && c != ',' && c != '-' && c != '+' && c != ' ') return false;
  }
  return digit;
}

}  // namespace

doc::Entity textEntity(std::string text, Vec2 at, double height, double rotation, const char* halign, const char* valign,
                       std::string font) {
  doc::Entity t;
  t.type = "text";
  t.props = {{"position", doc::Point{at.x, at.y}}, {"height", height}, {"rotation", rotation}, {"text", std::move(text)},
             {"multiline", false}, {"halign", std::string(halign)}, {"valign", std::string(valign)},
             {"font", std::move(font)}, {"width", 0.0}};
  return t;
}

double textWidth(const std::string& text, double height, const std::string& font) {
  double most = 0;
  std::u32string line;
  for (const char32_t c : utf32(text) + U"\n") {
    if (c != U'\n') {
      line += c;
      continue;
    }
    most = std::max(most, lineWidth(font, line));
    line.clear();
  }
  return most * height / StrokeFont::kCapHeight;
}

Marks leaderMarks(const doc::Entity& e, double tol, std::vector<doc::Entity>* texts) {
  Marks out;
  const doc::Points& p = prop<doc::Points>(e, "points");
  const double h = prop<double>(e, "height");
  if (p.size() < 2) return out;
  Stroke line;
  for (const auto& q : p) line.push_back({q.x, q.y});
  const Vec2 tip = line[0], back = geom2d::unit(line[1] - tip);
  const std::string& kind = prop<std::string>(e, "tip");
  if (kind == "arrow" && geom2d::dist(tip, line[1]) > h) {
    const Vec2 n = geom2d::perp(back) * (h / 6), base = tip + back * h;
    out.fills.push_back({{tip, base + n, base - n}});
    line[0] = base;
  } else if (kind == "dot") {
    out.fills.push_back({geom2d::tessellate(geom2d::Circle{tip, h / 5}, std::max(tol, h / 200))});
    out.fills.back()[0].pop_back();
  }
  const std::string& text = prop<std::string>(e, "text");
  const Vec2 last = line.back(), along = last - line[line.size() - 2];
  const double side = along.x < 0 ? -1 : 1;
  if (!text.empty()) {
    const Vec2 end = last + Vec2{side * h, 0};
    if (std::abs(along.y) > 1e-9 * std::abs(along.x)) line.push_back(end);
    doc::Entity t = textEntity(text, line.back() + Vec2{side * h * 0.4, 0}, h, 0, side < 0 ? "right" : "left", "middle",
                               prop<std::string>(e, "font"));
    if (texts) {
      texts->push_back(std::move(t));
    } else {
      out.append(textMarks(t, tol));
    }
  }
  out.strokes.push_back(std::move(line));
  return out;
}

std::vector<Stroke> centreStrokes(const doc::Entity& e, double beyond) {
  const doc::Points& p = prop<doc::Points>(e, "points");
  if (p.size() != 2) return {};
  const Vec2 a{p[0].x, p[0].y}, b{p[1].x, p[1].y};
  const double d = geom2d::dist(a, b);
  if (!(d > 0)) return {};
  if (prop<std::string>(e, "kind") == "line") {
    const Vec2 u = (b - a) / d;
    return {{a - u * beyond, b + u * beyond}};
  }
  std::vector<Stroke> out;
  const double reach = d + beyond, cross = std::min(beyond, reach / 3), gap = cross / 2;
  for (const Vec2 u : {Vec2{1, 0}, Vec2{0, 1}}) {
    out.push_back({a - u * cross, a + u * cross});
    for (const double s : {-1.0, 1.0}) out.push_back({a + u * (s * (cross + gap)), a + u * (s * reach)});
  }
  return out;
}

Marks tableMarks(const doc::Entity& e, double tol, std::vector<doc::Entity>* texts) {
  Marks out;
  const auto &columns = prop<doc::Numbers>(e, "columns"), &rows = prop<doc::Numbers>(e, "rows");
  const auto& cells = prop<doc::Strings>(e, "cells");
  const double h = prop<double>(e, "height"), pad = 0.5 * h;
  const bool header = prop<bool>(e, "header");
  const auto& font = prop<std::string>(e, "font");
  const Vec2 at = doc::vec(prop<doc::Point>(e, "position"));
  double w = 0, d = 0;
  for (const double c : columns) w += c;
  for (const double r : rows) d += r;
  double x = 0, y = 0;
  out.strokes.push_back({at, at - Vec2{0, d}});
  for (const double c : columns) x += c, out.strokes.push_back({at + Vec2{x, 0}, at + Vec2{x, -d}});
  out.strokes.push_back({at, at + Vec2{w, 0}});
  for (const double r : rows) y += r, out.strokes.push_back({at + Vec2{0, -y}, at + Vec2{w, -y}});
  y = 0;
  for (size_t r = 0; r < rows.size(); ++r) {
    x = 0;
    for (size_t c = 0; c < columns.size(); ++c) {
      const size_t i = r * columns.size() + c;
      if (i < cells.size() && !cells[i].empty()) {
        const bool right = numeric(cells[i]) && !(header && r == 0);
        doc::Entity t = textEntity(cells[i], at + Vec2{right ? x + columns[c] - pad : x + pad, -(y + rows[r] / 2)}, h, 0,
                                   right ? "right" : "left", "middle", font);
        if (texts) {
          t.props["fit_width"] = columns[c] - 2 * pad;
          texts->push_back(std::move(t));
        } else {
          Marks marks = textMarks(t, tol);
          squeeze(marks, t, columns[c] - 2 * pad);
          out.append(std::move(marks));
        }
      }
      x += columns[c];
    }
    y += rows[r];
  }
  return out;
}

std::string filled(const std::string& text, const std::map<std::string, std::string>& texts) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    const size_t end = text[i] == '{' ? text.find('}', i) : std::string::npos;
    if (end != std::string::npos) {
      if (const auto it = texts.find(text.substr(i + 1, end - i - 1)); it != texts.end()) {
        out += it->second;
        i = end;
        continue;
      }
    }
    out += text[i];
  }
  return out;
}

std::string fieldText(const doc::Entity& e, const doc::Strings* values, const std::map<std::string, std::string>* texts) {
  std::string text = prop<std::string>(e, "text");
  const std::string& tag = prop<std::string>(e, "tag");
  for (size_t i = 0; values && i + 1 < values->size(); i += 2) {
    if ((*values)[i] == tag) text = (*values)[i + 1];
  }
  return texts ? filled(text, *texts) : text;
}

Marks fieldMarks(const doc::Entity& e, const doc::Strings* values, const std::map<std::string, std::string>* texts, double tol) {
  const std::string text = fieldText(e, values, texts);
  if (text.empty()) return {};
  const doc::Entity t = textEntity(text, doc::vec(prop<doc::Point>(e, "position")), prop<double>(e, "height"), prop<double>(e, "rotation"),
                               prop<std::string>(e, "halign").c_str(), prop<std::string>(e, "valign").c_str(), prop<std::string>(e, "font"));
  Marks out = textMarks(t, tol);
  squeeze(out, t, prop<double>(e, "width"));
  return out;
}

}  // namespace aiocad::draw2d
