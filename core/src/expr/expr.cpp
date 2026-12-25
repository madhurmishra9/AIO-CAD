// SPDX-License-Identifier: GPL-3.0-or-later
#include "expr/expr.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <numbers>

namespace aiocad::expr {

namespace {

constexpr double kDeg = 180.0 / std::numbers::pi;  // degrees per radian
constexpr double kInch = 25.4;
constexpr double kFoot = 304.8;

struct UnitDef {
  std::string_view name;
  Quantity q;
};

constexpr std::array kUnits{
    UnitDef{"mm", {1.0, 1, 0}},     UnitDef{"cm", {10.0, 1, 0}},     UnitDef{"m", {1000.0, 1, 0}},
    UnitDef{"km", {1e6, 1, 0}},     UnitDef{"in", {kInch, 1, 0}},    UnitDef{"inch", {kInch, 1, 0}},
    UnitDef{"ft", {kFoot, 1, 0}},   UnitDef{"foot", {kFoot, 1, 0}},  UnitDef{"feet", {kFoot, 1, 0}},
    UnitDef{"yd", {914.4, 1, 0}},   UnitDef{"deg", {1.0, 0, 1}},     UnitDef{"rad", {kDeg, 0, 1}},
};

constexpr std::array<std::string_view, 15> kFunctions{"sqrt", "abs",  "min",  "max",  "round",
                                                      "floor", "ceil", "sin",  "cos",  "tan",
                                                      "asin",  "acos", "atan", "atan2", "hypot"};

const Quantity* findUnit(std::string_view n) {
  for (const auto& u : kUnits) {
    if (u.name == n) return &u.q;
  }
  return nullptr;
}

bool isFunction(std::string_view n) {
  return std::find(kFunctions.begin(), kFunctions.end(), n) != kFunctions.end();
}

bool identStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool identChar(char c) { return identStart(c) || (c >= '0' && c <= '9'); }
bool digit(char c) { return c >= '0' && c <= '9'; }

enum class Tok { End, Literal, Ident, Op, Feet, Inch, Degree };

struct Token {
  Tok kind = Tok::End;
  size_t pos = 0;
  Quantity q;            // Literal
  std::string_view text;  // Ident; Op: one character
};

// ------------------------------------------------------------------ lexer

class Lexer {
 public:
  explicit Lexer(std::string_view s) : s_(s) {}

  std::vector<Token> run() {
    std::vector<Token> out;
    for (;;) {
      skipSpace();
      Token t;
      t.pos = i_;
      if (i_ >= s_.size()) {
        out.push_back(t);
        return out;
      }
      const char c = s_[i_];
      if (digit(c) || (c == '.' && i_ + 1 < s_.size() && digit(s_[i_ + 1]))) {
        t.kind = Tok::Literal;
        t.q = literal();
      } else if (identStart(c)) {
        const size_t b = i_;
        while (i_ < s_.size() && identChar(s_[i_])) ++i_;
        t.kind = Tok::Ident;
        t.text = s_.substr(b, i_ - b);
      } else if (c == '\'') {
        t.kind = Tok::Feet;
        ++i_;
      } else if (c == '"') {
        t.kind = Tok::Inch;
        ++i_;
      } else if (static_cast<unsigned char>(c) == 0xC2 && i_ + 1 < s_.size() &&
                 static_cast<unsigned char>(s_[i_ + 1]) == 0xB0) {  // "°" in UTF-8
        t.kind = Tok::Degree;
        i_ += 2;
      } else if (std::string_view("+-*/^(),").find(c) != std::string_view::npos) {
        t.kind = Tok::Op;
        t.text = s_.substr(i_, 1);
        ++i_;
      } else {
        throw ExprError(i_, "unexpected character '" + std::string(1, c) + "'");
      }
      out.push_back(t);
    }
  }

 private:
  void skipSpace() {
    while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' || s_[i_] == '\r')) ++i_;
  }

  // A decimal number at i_, or nullopt (i_ unchanged).
  std::optional<double> number() {
    const size_t b = i_;
    size_t j = i_;
    while (j < s_.size() && digit(s_[j])) ++j;
    if (j < s_.size() && s_[j] == '.') {
      ++j;
      while (j < s_.size() && digit(s_[j])) ++j;
    }
    if (j == b || (j == b + 1 && s_[b] == '.')) return std::nullopt;
    if (j < s_.size() && (s_[j] == 'e' || s_[j] == 'E')) {
      size_t k = j + 1;
      if (k < s_.size() && (s_[k] == '+' || s_[k] == '-')) ++k;
      if (k < s_.size() && digit(s_[k])) {
        while (k < s_.size() && digit(s_[k])) ++k;
        j = k;
      }
    }
    const std::string text(s_.substr(b, j - b));
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size()) throw ExprError(b, "bad number");
    i_ = j;
    return v;
  }

  // An integer at i_ (digits only), or nullopt.
  std::optional<double> integer() {
    const size_t b = i_;
    while (i_ < s_.size() && digit(s_[i_])) ++i_;
    if (i_ == b) return std::nullopt;
    return std::strtod(std::string(s_.substr(b, i_ - b)).c_str(), nullptr);
  }

  // Inches at i_: N"  N/D"  W-N/D"  W N/D". Returns millimetres; i_ unchanged when none.
  std::optional<double> inches() {
    const size_t start = i_;
    auto fail = [&]() -> std::optional<double> {
      i_ = start;
      return std::nullopt;
    };
    auto fraction = [&]() -> std::optional<double> {  // N/D at i_
      const size_t b = i_;
      auto n = integer();
      if (!n || i_ >= s_.size() || s_[i_] != '/') {
        i_ = b;
        return std::nullopt;
      }
      ++i_;
      auto d = integer();
      if (!d) {
        i_ = b;
        return std::nullopt;
      }
      if (*d == 0) throw ExprError(b, "division by zero in a fraction");
      return *n / *d;
    };
    double total = 0;
    if (auto f = fraction()) {
      total = *f;
    } else {
      auto whole = number();
      if (!whole) return fail();
      total = *whole;
      if (i_ < s_.size() && (s_[i_] == '-' || s_[i_] == ' ')) {
        const size_t sep = i_;
        ++i_;
        if (auto f = fraction()) {
          total += *f;
        } else {
          i_ = sep;
        }
      }
    }
    if (i_ >= s_.size() || s_[i_] != '"') return fail();
    ++i_;
    return total * kInch;
  }

  Quantity literal() {
    const size_t b = i_;
    if (auto in = inches()) return {*in, 1, 0};
    auto v = number();
    if (!v) throw ExprError(b, "bad number");
    if (i_ < s_.size() && s_[i_] == '\'') {  // feet, maybe followed by inches: 4'6"  4'-6"  4' 6 1/2"
      ++i_;
      double mm = *v * kFoot;
      const size_t afterFeet = i_;
      if (i_ < s_.size() && s_[i_] == '-') ++i_;
      while (i_ < s_.size() && s_[i_] == ' ') ++i_;
      if (auto in = inches()) {
        mm += *in;
      } else {
        i_ = afterFeet;
      }
      return {mm, 1, 0};
    }
    return {*v, 0, 0};
  }

  std::string_view s_;
  size_t i_ = 0;
};

// ------------------------------------------------------------------ parser + evaluator

class Parser {
 public:
  Parser(std::vector<Token> toks, const Context& ctx, std::vector<std::string>* names)
      : t_(std::move(toks)), ctx_(ctx), names_(names) {}

  Quantity run() {
    Quantity q = expression();
    if (peek().kind != Tok::End) throw ExprError(peek().pos, "unexpected '" + spell(peek()) + "'");
    return q;
  }

 private:
  bool collecting() const { return names_ != nullptr; }

  const Token& peek() const { return t_[i_]; }
  const Token& take() { return t_[i_ < t_.size() - 1 ? i_++ : i_]; }
  bool isOp(char c) const { return peek().kind == Tok::Op && peek().text[0] == c; }

  static std::string spell(const Token& t) {
    switch (t.kind) {
      case Tok::End: return "end";
      case Tok::Literal: return "number";
      case Tok::Feet: return "'";
      case Tok::Inch: return "\"";
      case Tok::Degree: return "°";
      default: return std::string(t.text);
    }
  }

  struct Depth {
    explicit Depth(Parser& p) : p_(p) {
      if (++p_.depth_ > kMaxDepth) throw ExprError(p_.peek().pos, "expression nested too deeply");
    }
    ~Depth() { --p_.depth_; }
    Parser& p_;
  };

  // `a op b` for + - min max atan2 hypot: same dimension, with a plain number taking the length
  // unit (beside a length) or degrees (beside an angle).
  void unify(Quantity& a, Quantity& b, size_t pos, const char* what) const {
    if (collecting() || (a.length == b.length && a.angle == b.angle)) return;
    if (a.plain() && b.isLength()) {
      a = {a.value * ctx_.lengthUnit, 1, 0};
    } else if (b.plain() && a.isLength()) {
      b = {b.value * ctx_.lengthUnit, 1, 0};
    } else if (a.plain() && b.isAngle()) {
      a.angle = 1;
    } else if (b.plain() && a.isAngle()) {
      b.angle = 1;
    } else {
      throw ExprError(pos, std::string("can't ") + what + " " + describe(a) + " and " + describe(b));
    }
  }

  Quantity expression() {
    Quantity a = term();
    while (isOp('+') || isOp('-')) {
      const Token& op = take();
      Quantity b = term();
      unify(a, b, op.pos, op.text[0] == '+' ? "add" : "subtract");
      a.value = op.text[0] == '+' ? a.value + b.value : a.value - b.value;
    }
    return a;
  }

  Quantity term() {
    Quantity a = unary();
    while (isOp('*') || isOp('/')) {
      const Token& op = take();
      Quantity b = unary();
      if (op.text[0] == '*') {
        a = {a.value * b.value, a.length + b.length, a.angle + b.angle};
      } else {
        if (b.value == 0 && !collecting()) throw ExprError(op.pos, "division by zero");
        a = {a.value / b.value, a.length - b.length, a.angle - b.angle};
      }
      checkExponents(a, op.pos);
    }
    return a;
  }

  void checkExponents(const Quantity& q, size_t pos) const {
    if (collecting()) return;  // powers of units aren't worked out then
    if (std::abs(q.length) > 6 || std::abs(q.angle) > 6) throw ExprError(pos, "unit exponent out of range");
  }

  Quantity unary() {
    if (isOp('-')) {
      Depth d(*this);
      take();
      Quantity q = unary();
      q.value = -q.value;
      return q;
    }
    if (isOp('+')) {
      Depth d(*this);
      take();
      return unary();
    }
    return power();
  }

  Quantity power() {
    Quantity base = postfix();
    if (!isOp('^')) return base;
    const Token& op = take();
    Quantity e = unary();  // right-associative: 2^3^2 = 2^9; -x binds looser: -2^2 = -4
    if (collecting()) return base;
    if (!e.plain()) throw ExprError(op.pos, "an exponent must be a plain number");
    if (!base.plain()) {
      if (e.value != std::round(e.value)) throw ExprError(op.pos, "a unit can only be raised to a whole power");
      const int n = static_cast<int>(std::clamp(e.value, -7.0, 7.0));
      base.length *= n;
      base.angle *= n;
      checkExponents(base, op.pos);
    }
    base.value = std::pow(base.value, e.value);
    return base;
  }

  Quantity postfix() {
    Quantity q = primary();
    for (;;) {
      const Token& t = peek();
      Quantity unit;
      if (t.kind == Tok::Feet) {
        unit = {kFoot, 1, 0};
      } else if (t.kind == Tok::Inch) {
        unit = {kInch, 1, 0};
      } else if (t.kind == Tok::Degree) {
        unit = {1.0, 0, 1};
      } else if (t.kind == Tok::Ident && findUnit(t.text) && !(t_[i_ + 1].kind == Tok::Op && t_[i_ + 1].text == "(")) {
        unit = *findUnit(t.text);
      } else {
        return q;
      }
      if (!collecting() && !q.plain()) throw ExprError(t.pos, "a unit follows a value that already has one");
      take();
      if (t.kind == Tok::Ident && isOp('^')) {  // "6 m^2": the exponent belongs to the unit
        const Token& op = take();
        const Quantity e = unary();
        if (!collecting()) {
          if (!e.plain() || e.value != std::round(e.value) || std::abs(e.value) > 6) {
            throw ExprError(op.pos, "a unit can only be raised to a whole power");
          }
          const int n = static_cast<int>(e.value);
          unit = {std::pow(unit.value, n), unit.length * n, unit.angle * n};
        }
      }
      q = {q.value * unit.value, unit.length, unit.angle};
    }
  }

  Quantity primary() {
    const Token& t = take();
    switch (t.kind) {
      case Tok::Literal: return t.q;
      case Tok::Op:
        if (t.text == "(") {
          Depth d(*this);
          Quantity q = expression();
          expect(')');
          return q;
        }
        break;
      case Tok::Ident: return identifier(t);
      default: break;
    }
    throw ExprError(t.pos, t.kind == Tok::End ? "expression ends too early" : "unexpected '" + spell(t) + "'");
  }

  void expect(char c) {
    if (!isOp(c)) throw ExprError(peek().pos, std::string("expected '") + c + "'");
    take();
  }

  Quantity identifier(const Token& t) {
    if (isOp('(')) return call(t);
    if (t.text == "pi") return {std::numbers::pi, 0, 0};
    if (const Quantity* u = findUnit(t.text)) return *u;  // "m" alone: one metre
    if (isFunction(t.text)) throw ExprError(t.pos, std::string(t.text) + " needs arguments in ( )");
    if (collecting()) {
      if (std::find(names_->begin(), names_->end(), t.text) == names_->end()) names_->emplace_back(t.text);
      return {1, 0, 0};
    }
    std::optional<Quantity> v = ctx_.variable ? ctx_.variable(t.text) : std::nullopt;
    if (!v) throw ExprError(t.pos, "unknown variable '" + std::string(t.text) + "'");
    return *v;
  }

  Quantity call(const Token& fn) {
    if (!isFunction(fn.text)) throw ExprError(fn.pos, "unknown function '" + std::string(fn.text) + "'");
    take();  // (
    Depth d(*this);
    std::vector<Quantity> args;
    if (!isOp(')')) {
      args.push_back(expression());
      while (isOp(',')) {
        take();
        args.push_back(expression());
      }
    }
    expect(')');
    if (collecting()) return {1, 0, 0};
    return apply(fn, args);
  }

  Quantity apply(const Token& fn, std::vector<Quantity>& a) const {
    const std::string_view f = fn.text;
    const size_t want = (f == "min" || f == "max") ? 0 : (f == "atan2" || f == "hypot") ? 2 : 1;
    if (want == 0 ? a.empty() : a.size() != want) {
      throw ExprError(fn.pos, std::string(f) + (want == 0 ? " needs at least one argument"
                                                          : " takes " + std::to_string(want) + " argument" +
                                                                (want == 1 ? "" : "s")));
    }
    auto trigArg = [&](const Quantity& q) {
      if (!q.plain() && !q.isAngle()) throw ExprError(fn.pos, std::string(f) + " needs an angle, not a " + describe(q));
      return q.value / kDeg;  // degrees (plain numbers too) to radians
    };
    auto plainArg = [&](const Quantity& q) {
      if (!q.plain()) throw ExprError(fn.pos, std::string(f) + " needs a plain number, not a " + describe(q));
      return q.value;
    };
    if (f == "sqrt") {
      Quantity q = a[0];
      if (q.length % 2 || q.angle % 2) throw ExprError(fn.pos, "sqrt of a " + describe(q) + " has no unit");
      if (q.value < 0) throw ExprError(fn.pos, "sqrt of a negative number");
      return {std::sqrt(q.value), q.length / 2, q.angle / 2};
    }
    if (f == "abs") return {std::abs(a[0].value), a[0].length, a[0].angle};
    if (f == "round") return {std::round(a[0].value), a[0].length, a[0].angle};
    if (f == "floor") return {std::floor(a[0].value), a[0].length, a[0].angle};
    if (f == "ceil") return {std::ceil(a[0].value), a[0].length, a[0].angle};
    if (f == "min" || f == "max") {
      Quantity best = a[0];
      for (size_t k = 1; k < a.size(); ++k) {
        Quantity x = a[k];
        unify(best, x, fn.pos, "compare");
        if (f == "min" ? x.value < best.value : x.value > best.value) best = x;
      }
      return best;
    }
    if (f == "sin") return {std::sin(trigArg(a[0])), 0, 0};
    if (f == "cos") return {std::cos(trigArg(a[0])), 0, 0};
    if (f == "tan") return {std::tan(trigArg(a[0])), 0, 0};
    if (f == "asin" || f == "acos") {
      const double x = plainArg(a[0]);
      if (x < -1 || x > 1) throw ExprError(fn.pos, std::string(f) + " needs a value from -1 to 1");
      return {(f == "asin" ? std::asin(x) : std::acos(x)) * kDeg, 0, 1};
    }
    if (f == "atan") return {std::atan(plainArg(a[0])) * kDeg, 0, 1};
    Quantity y = a[0], x = a[1];
    unify(y, x, fn.pos, f == "atan2" ? "divide" : "combine");
    if (f == "atan2") return {std::atan2(y.value, x.value) * kDeg, 0, 1};
    return {std::hypot(y.value, x.value), y.length, y.angle};  // hypot
  }

  std::vector<Token> t_;
  size_t i_ = 0;
  int depth_ = 0;
  const Context& ctx_;
  std::vector<std::string>* names_;
};

std::vector<Token> lex(std::string_view text) {
  if (text.size() > kMaxLength) throw ExprError(kMaxLength, "expression is longer than 4096 characters");
  return Lexer(text).run();
}

}  // namespace

Quantity evaluate(std::string_view text, const Context& ctx) {
  Quantity q = Parser(lex(text), ctx, nullptr).run();
  if (!std::isfinite(q.value)) throw ExprError(0, "the result is not a finite number");
  return q;
}

double evaluateFor(std::string_view text, Expect expect, const Context& ctx) {
  const Quantity q = evaluate(text, ctx);
  switch (expect) {
    case Expect::Any: return q.value;
    case Expect::Number:
      if (!q.plain()) throw ExprError(0, "expected a plain number, got a " + describe(q));
      return q.value;
    case Expect::Length:
      if (q.isLength()) return q.value;
      if (q.plain()) return q.value * ctx.lengthUnit;
      throw ExprError(0, "expected a length, got a " + describe(q));
    case Expect::Angle:
      if (q.isAngle() || q.plain()) return q.value;
      throw ExprError(0, "expected an angle, got a " + describe(q));
  }
  return q.value;
}

std::string renameVariables(std::string_view text, const std::function<std::optional<std::string>(std::string_view)>& to) {
  std::string out;
  size_t at = 0;
  for (const Token& t : Lexer(text).run()) {
    if (t.kind != Tok::Ident || !validVariableName(t.text)) continue;
    const auto name = to(t.text);
    if (!name) continue;
    out += text.substr(at, t.pos - at);
    out += *name;
    at = t.pos + t.text.size();
  }
  return out += text.substr(at);
}

std::vector<std::string> variablesIn(std::string_view text) {
  std::vector<std::string> names;
  Context none;
  Parser(lex(text), none, &names).run();
  return names;
}

bool validVariableName(std::string_view name) {
  if (name.empty() || name.size() > 64 || !identStart(name[0])) return false;
  if (!std::all_of(name.begin(), name.end(), identChar)) return false;
  return name != "pi" && !findUnit(name) && !isFunction(name);
}

double lengthUnitOf(std::string_view units) {
  if (units == "mm") return 1.0;
  if (units == "cm") return 10.0;
  if (units == "m") return 1000.0;
  if (units == "in" || units == "ft-in") return kInch;
  throw Error(ErrorKind::InvalidArgument, "unknown units '" + std::string(units) + "'");
}

std::string describe(const Quantity& q) {
  if (q.plain()) return "plain number";
  if (q.isLength()) return "length";
  if (q.isAngle()) return "angle";
  if (q.length == 2 && q.angle == 0) return "area";
  if (q.length == 3 && q.angle == 0) return "volume";
  std::string s;
  auto part = [&](const char* n, int e) {
    if (e == 0) return;
    if (!s.empty()) s += "·";
    s += n;
    if (e != 1) s += "^" + std::to_string(e);
  };
  part("length", q.length);
  part("angle", q.angle);
  return "quantity of " + s;
}

}  // namespace aiocad::expr
