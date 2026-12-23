// SPDX-License-Identifier: GPL-3.0-or-later
#include "solver/sketch.h"

#include <Eigen/Dense>
#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <map>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <unordered_map>
#include <utility>

#include "GCS.h"
#include "error.h"
#include "solver/internal.h"

namespace aiocad::solver {

namespace {

using geom2d::cross;
using geom2d::dist;
using geom2d::dot;
using geom2d::norm;

// ---------------------------------------------------------------- slots
// Every value of a sketch has a slot: x and y of each point, then a radius per curve.
size_t slotX(int p) { return 2 * size_t(p); }
size_t slotY(int p) { return 2 * size_t(p) + 1; }
size_t slotR(const Sketch& s, int c) { return 2 * s.points.size() + size_t(c); }
size_t slotCount(const Sketch& s) { return 2 * s.points.size() + s.curves.size(); }

double slotValue(const Sketch& s, size_t slot) {
  const size_t np = 2 * s.points.size();
  if (slot >= np) return s.curves[slot - np].radius;
  const Vec2 p = s.points[slot / 2].at;
  return slot % 2 ? p.y : p.x;
}

// Which way round each rule is on the original geometry, so that a solution keeps it: the sign of
// an offset or angle, the side of a line, tangent from inside or outside.
std::vector<int> orientations(const Sketch& s) {
  std::vector<int> out(s.rules.size(), 1);
  const auto at = [&](int p) { return s.points[p].at; };
  const auto side = [&](Vec2 p, const SketchCurve& l) {
    return cross(at(l.b) - at(l.a), p - at(l.a)) >= 0 ? 1 : -1;
  };
  for (size_t i = 0; i < s.rules.size(); ++i) {
    const SketchRule& r = s.rules[i];
    if (r.rule == Rule::DistanceX) out[i] = at(r.p[1]).x >= at(r.p[0]).x ? 1 : -1;
    if (r.rule == Rule::DistanceY) out[i] = at(r.p[1]).y >= at(r.p[0]).y ? 1 : -1;
    if (r.rule == Rule::DistanceLine) out[i] = side(at(r.p[0]), s.curves[r.c[0]]);
    if (r.rule == Rule::Angle) out[i] = signedAngle(s, r) >= 0 ? 1 : -1;
    if (r.rule == Rule::Tangent) {
      const SketchCurve &a = s.curves[r.c[0]], &b = s.curves[r.c[1]];
      if (a.kind == CurveKind::Line) {
        out[i] = side(at(b.centre), a);
      } else if (b.kind == CurveKind::Line) {
        out[i] = side(at(a.centre), b);
      } else {
        const double d = dist(at(a.centre), at(b.centre));
        const double inside = std::abs(d - std::abs(a.radius - b.radius)), outside = std::abs(d - (a.radius + b.radius));
        out[i] = outside <= inside ? 1 : -1;
      }
    }
  }
  return out;
}

struct Classes {
  std::vector<int> parent;
  explicit Classes(size_t n) : parent(n) {
    for (size_t i = 0; i < n; ++i) parent[i] = int(i);
  }
  int root(int i) {
    while (parent[i] != i) i = parent[i] = parent[parent[i]];
    return i;
  }
  bool join(int a, int b) {
    a = root(a), b = root(b);
    if (a == b) return false;
    parent[std::max(a, b)] = std::min(a, b);
    return true;
  }
};

// A sketch as a PlaneGCS system, with shared unknowns, moved to its own origin and scaled to about 1.
class Model {
 public:
  // `use`: which rules to include (null: all). `mayMove`: the slots that may change (null: all).
  Model(const Sketch& s, const std::vector<int>& orient, const std::vector<char>* use,
        const std::vector<char>* mayMove, const Targets* targets)
      : s_(s), classes_(slotCount(s) + 1), ground_(int(slotCount(s))) {
    frame(targets);
    collect(use, mayMove);
    if (!clash_.empty()) return;
    build(orient);
  }

  // Rules that contradict each other by sharing values alone; such a model can't be solved.
  const std::vector<int>& clash() const { return clash_; }

  bool solve(const CancelFn& cancelled) {
    if (unknowns_.empty()) return true;
    sys_.cancelled = cancelled;
    sys_.declareUnknowns(unknowns_);
    sys_.initSolution(GCS::DogLeg);
    const GCS::SolveStatus st = sys_.solve(GCS::DogLeg);
    sys_.applySolution();
    return st == GCS::SolveStatus::Success || st == GCS::SolveStatus::Converged;
  }

  // Moves as close to the targets as the rules allow, starting from values that keep the rules.
  //
  // Each step goes along what the rules leave free (the null space of their gradients) and then
  // back onto the rules; damping grows when a step doesn't get closer. PlaneGCS has its own way of
  // meeting soft goals, but it stalls when the rules already hold to the last digit.
  void seek(const Targets& t, const CancelFn& cancelled) {
    index();
    if (goals_.empty()) {
      for (const auto& p : t.points) {
        goals_.push_back(classOf_[slotX(p.point)]);
        goals_.push_back(classOf_[slotY(p.point)]);
      }
      for (const auto& r : t.radii) goals_.push_back(classOf_[slotR(s_, r.curve)]);
      connect();
    }
    std::vector<double> want;
    for (const auto& p : t.points) {
      want.push_back(nx(p.at.x));
      want.push_back(ny(p.at.y));
    }
    for (const auto& r : t.radii) want.push_back(r.radius * scale_);

    const Eigen::Index n = Eigen::Index(seekUnknowns_.size()), m = Eigen::Index(seekRows_.size());
    // Goals on unknowns: the column and the wanted value.
    std::vector<std::pair<Eigen::Index, double>> goal;
    for (size_t i = 0; i < goals_.size(); ++i) {
      const auto it = seekIndex_.find(&val_[size_t(goals_[i])]);
      if (it != seekIndex_.end()) goal.push_back({it->second, want[i]});
    }
    if (goal.empty() || n == 0) return;
    const Eigen::Index k = Eigen::Index(goal.size());
    const auto x = [&](Eigen::Index i) -> double& { return *seekUnknowns_[size_t(i)]; };
    const auto miss = [&] {
      double e = 0;
      for (auto [c, w] : goal) e += (w - x(c)) * (w - x(c));
      return e;
    };
    const auto residuals = [&] {
      Eigen::VectorXd r(m);
      for (Eigen::Index i = 0; i < m; ++i) r[i] = seekRows_[size_t(i)]->c->error();
      return r;
    };

    double damping = 1e-9, err = miss();
    for (int iter = 0; iter < 60 && err > 1e-26; ++iter) {
      if (cancelled && cancelled()) return;
      Eigen::MatrixXd jt = Eigen::MatrixXd::Zero(n, m);
      for (Eigen::Index i = 0; i < m; ++i) {
        for (auto [_, p] : seekRows_[size_t(i)]->params) jt(seekIndex_.at(p), i) = seekRows_[size_t(i)]->c->grad(p);
      }
      if (!jt.allFinite()) return;
      Eigen::ColPivHouseholderQR<Eigen::MatrixXd> qr;
      qr.setThreshold(1e-8);
      if (m) qr.compute(jt);  // Eigen reads past the end for no columns
      const Eigen::Index rank = m ? qr.rank() : 0;
      if (rank == n) return;  // nothing is free
      const Eigen::MatrixXd q = m ? Eigen::MatrixXd(qr.householderQ()) : Eigen::MatrixXd::Identity(n, n);
      const auto onto = [&](const Eigen::VectorXd& r) -> Eigen::VectorXd {
        if (rank == 0) return Eigen::VectorXd::Zero(n);
        const Eigen::VectorXd b = -(qr.colsPermutation().transpose() * r).head(rank);
        const Eigen::VectorXd y =
            qr.matrixR().topLeftCorner(rank, rank).template triangularView<Eigen::Upper>().transpose().solve(b);
        return q.leftCols(rank) * y;
      };
      // Rows of the null space basis at the goals.
      Eigen::MatrixXd z(k, n - rank);
      Eigen::VectorXd e(k);
      for (Eigen::Index i = 0; i < k; ++i) {
        z.row(i) = q.row(goal[size_t(i)].first).tail(n - rank);
        e[i] = goal[size_t(i)].second - x(goal[size_t(i)].first);
      }
      const Eigen::MatrixXd zz = z * z.transpose();
      std::vector<double> before(static_cast<size_t>(n));
      for (Eigen::Index i = 0; i < n; ++i) before[size_t(i)] = x(i);
      bool moved = false;
      double length = 0;
      while (damping < 1e6) {
        // The damped least-squares step, in the (small) space of the goals.
        Eigen::MatrixXd a = zz;
        a.diagonal().array() += damping;
        Eigen::VectorXd d = q.rightCols(n - rank) * (z.transpose() * a.ldlt().solve(e));
        const double longest = d.lpNorm<Eigen::Infinity>();
        bool ok = std::isfinite(longest) && longest < 0.5;
        if (ok) {
          for (Eigen::Index i = 0; i < n; ++i) x(i) = before[size_t(i)] + d[i];
          double last = HUGE_VAL;
          for (int c = 0; c < 12 && ok; ++c) {
            const Eigen::VectorXd r = residuals();
            const double worst = m ? r.lpNorm<Eigen::Infinity>() : 0;
            if (worst < 1e-14 || (worst < 1e-12 && worst > 0.5 * last)) break;
            ok = std::isfinite(worst) && worst < 0.7 * last && c < 11;
            last = worst;
            if (!ok) break;
            const Eigen::VectorXd back = onto(r);
            ok = back.allFinite();
            for (Eigen::Index i = 0; ok && i < n; ++i) x(i) += back[i];
          }
        }
        const double now = ok ? miss() : HUGE_VAL;
        if (now < err) {
          length = longest;
          moved = true;
          damping = std::max(1e-12, damping * 0.1);
          const double gain = err - now;
          err = now;
          if (gain < 1e-13 * err) length = 0;  // as near as it gets
          break;
        }
        for (Eigen::Index i = 0; i < n; ++i) x(i) = before[size_t(i)];
        if (longest < 1e-11) break;
        damping = std::max(damping * 8, 1e-6);
      }
      if (damping >= 1e6) damping = 1e-3;
      if (!moved || length < 1e-11) return;
    }
  }

  // Do the rules hold on the current values (to the solver's accuracy)?
  bool settled() {
    index();
    for (const Row& row : rows_) {
      if (!(std::abs(row.c->error()) < 1e-10)) return false;
    }
    return true;
  }

  // A few minimum-change Newton steps on every rule (not on targets), for the last digits.
  void polish(int steps) {
    index();
    for (int k = 0; k < steps && !rows_.empty() && !unknowns_.empty(); ++k) {
      Eigen::VectorXd r;
      const Eigen::MatrixXd j = jacobian(&r);
      if (!r.allFinite() || !j.allFinite() || r.lpNorm<Eigen::Infinity>() < 1e-15) return;
      Eigen::CompleteOrthogonalDecomposition<Eigen::MatrixXd> cod;
      cod.setThreshold(1e-9);
      cod.compute(j);
      const Eigen::VectorXd d = cod.solve(-r);
      if (!d.allFinite() || d.norm() > 1) return;
      for (Eigen::Index i = 0; i < d.size(); ++i) *unknowns_[size_t(i)] += d[i];
    }
  }

  // Walks to the nearest least-squares compromise; what doesn't hold there is in conflict.
  std::vector<int> conflicts(const CancelFn& cancelled) {
    index();
    if (rows_.empty()) return {};
    double lambda = 1e-3;
    Eigen::VectorXd r;
    Eigen::MatrixXd j = jacobian(&r);
    double err = r.squaredNorm();
    const int maxSteps = unknowns_.empty() ? 0 : unknowns_.size() > 400 ? 10 : 200;
    for (int k = 0; k < maxSteps && std::isfinite(err); ++k) {
      if (cancelled && cancelled()) break;
      Eigen::MatrixXd a = j.transpose() * j;
      a.diagonal().array() += lambda;
      const Eigen::VectorXd d = a.ldlt().solve(-(j.transpose() * r));
      if (!d.allFinite()) break;
      std::vector<double> before(unknowns_.size());
      for (size_t i = 0; i < before.size(); ++i) before[i] = *unknowns_[i], *unknowns_[i] += d[Eigen::Index(i)];
      Eigen::VectorXd r2;
      Eigen::MatrixXd j2 = jacobian(&r2);
      const double err2 = r2.squaredNorm();
      if (std::isfinite(err2) && err2 <= err) {
        const bool done = d.norm() < 1e-12 || err - err2 < 1e-14 * err;
        r = r2, j = j2, err = err2, lambda = std::max(1e-12, lambda * 0.2);
        if (done) break;
      } else {
        for (size_t i = 0; i < before.size(); ++i) *unknowns_[i] = before[i];
        lambda *= 8;
        if (lambda > 1e8) break;
      }
    }
    const double worst = r.lpNorm<Eigen::Infinity>();
    std::set<int> out;
    if (worst < 1e-9) return {};
    for (size_t i = 0; i < rows_.size(); ++i) {
      if (!(std::abs(r[Eigen::Index(i)]) > 0.02 * worst) || rows_[i].rule < 0) continue;
      const int rule = rows_[i].rule;
      out.insert(rule);
      if (!rows_[i].params.empty()) continue;
      // Everything it is about is pinned: by these.
      for (size_t slot : slotsOf(s_.rules[size_t(rule)])) {
        for (int e : path(int(slot), ground_)) out.insert(e);
      }
    }
    if (out.size() == 1) {  // it contradicts what its own points share
      const SketchRule& rule = s_.rules[size_t(*out.begin())];
      if (rule.p[0] >= 0 && rule.p[1] >= 0) {
        for (auto [a, b] : {std::pair{slotX(rule.p[0]), slotX(rule.p[1])}, {slotY(rule.p[0]), slotY(rule.p[1])}}) {
          for (int e : path(int(a), int(b))) out.insert(e);
        }
      }
    }
    return {out.begin(), out.end()};
  }

  // The sketch with the solved values.
  Sketch result() const {
    Sketch out = s_;
    const auto value = [&](size_t slot) {
      const double old = slotValue(s_, slot);
      const int c = classOf_[slot];
      if (known_[size_t(c)]) return frozen_[slot] ? old : *known_[size_t(c)];
      const double v = val_[size_t(c)];
      const size_t np = 2 * s_.points.size();
      const double now = slot >= np ? v / scale_ : v / scale_ + (slot % 2 ? origin_.y : origin_.x);
      return now;
    };
    for (size_t i = 0; i < out.points.size(); ++i) out.points[i].at = {value(2 * i), value(2 * i + 1)};
    for (size_t i = 0; i < out.curves.size(); ++i) {
      if (out.curves[i].kind != CurveKind::Line) out.curves[i].radius = value(2 * s_.points.size() + i);
    }
    // Solving moves some values by rounding alone: those keep their old value, class by class.
    const double tiny = 1e-11 + 1e-14 / scale_;
    std::map<int, bool> same;
    for (size_t slot = 0; slot < slotCount(s_); ++slot) {
      const bool eq = std::abs(slotValue(out, slot) - slotValue(s_, slot)) <= tiny;
      auto [it, fresh] = same.try_emplace(classOf_[slot], eq);
      if (!fresh) it->second = it->second && eq;
    }
    for (size_t i = 0; i < out.points.size(); ++i) {
      if (same[classOf_[2 * i]]) out.points[i].at.x = s_.points[i].at.x;
      if (same[classOf_[2 * i + 1]]) out.points[i].at.y = s_.points[i].at.y;
    }
    for (size_t i = 0; i < out.curves.size(); ++i) {
      if (same[classOf_[2 * s_.points.size() + i]]) out.curves[i].radius = s_.curves[i].radius;
    }
    return out;
  }

  struct Freedom {
    int dof = 0;
    std::vector<char> slots;  // per slot: can it change?
    std::vector<Analysis::Redundant> redundant;
  };

  // Degrees of freedom from the rules' gradients, by orthogonalising them one after another (so a
  // rule that adds nothing is the later one, and we know which earlier ones imply it). Values can
  // look stuck where the geometry is at an extreme (the top of a circle), so it is measured again
  // a small step away along what is free.
  Freedom freedom(const CancelFn& cancelled) {
    index();
    const Eigen::Index n = Eigen::Index(unknowns_.size()), m = Eigen::Index(rows_.size());
    Freedom out;
    out.slots.assign(slotCount(s_), 0);
    std::vector<char> movable(unknowns_.size(), 0);

    Eigen::VectorXd r;
    Eigen::MatrixXd j = n ? jacobian(&r) : Eigen::MatrixXd(m, 0);
    std::vector<Eigen::Index> independent;
    std::map<Eigen::Index, std::vector<int>> implied;  // dependent row -> rules
    Eigen::MatrixXd q(n, std::min(n, m)), l = Eigen::MatrixXd::Zero(std::min(n, m), std::min(n, m));
    Eigen::Index rank = 0;
    const auto orthogonalise = [&](const Eigen::MatrixXd& jac, bool record) {
      for (Eigen::Index i = 0; i < m; ++i) {
        if (cancelled && (i % 64) == 0 && cancelled()) throw Error(ErrorKind::Cancelled, "cancelled");
        if (!record && !std::binary_search(independent.begin(), independent.end(), i)) continue;
        Eigen::VectorXd v = jac.row(i).transpose();
        const double size = v.norm();
        // PlaneGCS gives equal lengths a gradient of 1e-10 where it is zero.
        const bool some = size > 1e-8 && std::isfinite(size);
        Eigen::VectorXd c = Eigen::VectorXd::Zero(rank);
        if (some) {
          v /= size;
          for (int pass = 0; pass < 2; ++pass) {
            const Eigen::VectorXd d = q.leftCols(rank).transpose() * v;
            v -= q.leftCols(rank) * d;
            c += d;
          }
        }
        const double left = some ? v.norm() : 0;
        if (left > 1e-7 && rank < q.cols()) {
          q.col(rank) = v / left;
          l.row(rank).head(rank) = c.transpose();
          l(rank, rank) = left;
          if (record) independent.push_back(i);
          ++rank;
        } else if (record) {
          std::set<int> by;
          if (const int rule = rows_[size_t(i)].rule; !some && rule >= 0 && s_.rules[size_t(rule)].rule == Rule::Equal) {
            // The lengths are the same by the values the lines' points share: name what shares them.
            const auto slots = slotsOf(s_.rules[size_t(rule)]);
            for (auto a = slots.begin(); a != slots.end(); ++a) {
              for (auto b = std::next(a); b != slots.end(); ++b) {
                if (classOf_[size_t(*a)] != classOf_[size_t(*b)]) continue;
                for (int e : path(int(*a), int(*b))) by.insert(e);
              }
            }
          }
          if (rank > 0 && some) {
            const Eigen::VectorXd k =
                l.topLeftCorner(rank, rank).transpose().template triangularView<Eigen::Upper>().solve(c);
            for (Eigen::Index t = 0; t < rank; ++t) {
              const int rule = rows_[size_t(independent[size_t(t)])].rule;
              if (std::abs(k[t]) > 1e-5 && rule >= 0) by.insert(rule);
            }
          }
          implied[i] = {by.begin(), by.end()};
        }
      }
    };
    const auto markMovable = [&] {
      for (Eigen::Index i = 0; i < n; ++i) {
        const double left = 1 - (rank ? q.row(i).head(rank).squaredNorm() : 0.0);
        if (left > 1e-8) movable[size_t(i)] = 1;
      }
    };
    orthogonalise(j, true);
    markMovable();

    int singular = 0;
    if (n > rank) {
      std::vector<double> before(unknowns_.size());
      for (size_t i = 0; i < before.size(); ++i) before[i] = *unknowns_[i];
      std::mt19937 gen(20261223);
      std::uniform_real_distribution<double> u(-1, 1);
      Eigen::VectorXd step(n);
      for (Eigen::Index i = 0; i < n; ++i) step[i] = double(gen() % 2001) / 1000.0 - 1;
      step -= q.leftCols(rank) * (q.leftCols(rank).transpose() * step);
      const double biggest = step.lpNorm<Eigen::Infinity>();
      if (biggest > 0) step *= 0.003 / biggest;
      for (Eigen::Index i = 0; i < n; ++i) *unknowns_[size_t(i)] += step[i];
      // Back onto the rules, with the factors we already have (chord Newton).
      Eigen::VectorXd r1;
      Eigen::MatrixXd j1;
      for (int k = 0; k < 6 && rank > 0; ++k) {
        j1 = jacobian(&r1);
        Eigen::VectorXd b(rank);
        for (Eigen::Index t = 0; t < rank; ++t) {
          const Eigen::Index i = independent[size_t(t)];
          b[t] = -r1[i] / std::max(j.row(i).norm(), 1e-300);
        }
        if (!b.allFinite() || b.lpNorm<Eigen::Infinity>() < 1e-13) break;
        const Eigen::VectorXd y = l.topLeftCorner(rank, rank).template triangularView<Eigen::Lower>().solve(b);
        const Eigen::VectorXd d = q.leftCols(rank) * y;
        if (!d.allFinite() || d.norm() > 0.1) break;
        for (Eigen::Index i = 0; i < n; ++i) *unknowns_[size_t(i)] += d[i];
      }
      j1 = jacobian(&r1);
      if (r1.allFinite() && j1.allFinite()) {
        // A rule that looked implied but is broken a step away isn't: the geometry was at a
        // special position.
        std::set<int> broken;
        for (auto it = implied.begin(); it != implied.end();) {
          if (std::abs(r1[it->first]) > 1e-7) {
            ++singular;
            broken.insert(rows_[size_t(it->first)].rule);
            it = implied.erase(it);
          } else {
            ++it;
          }
        }
        rank = 0;
        const Eigen::MatrixXd keep = j1;
        orthogonalise(keep, false);
        markMovable();
      }
      for (size_t i = 0; i < before.size(); ++i) *unknowns_[i] = before[i];
    }
    out.dof = std::max(0, int(n) - int(independent.size()) - singular);
    if (out.dof == 0) std::fill(movable.begin(), movable.end(), 0);

    for (size_t slot = 0; slot < out.slots.size(); ++slot) {
      if (!used_[slot]) continue;
      const auto it = index_.find(&val_[size_t(classOf_[slot])]);
      out.slots[slot] = it != index_.end() && movable[size_t(it->second)];
    }
    // Rules that say nothing: every row implied, and no shared value of their own.
    std::map<int, std::pair<int, int>> rows;  // rule -> rows, implied rows
    std::map<int, std::set<int>> by;
    for (Eigen::Index i = 0; i < m; ++i) {
      const int rule = rows_[size_t(i)].rule;
      if (rule < 0) continue;
      auto& c = rows[rule];
      ++c.first;
      if (auto it = implied.find(i); it != implied.end()) {
        ++c.second;
        by[rule].insert(it->second.begin(), it->second.end());
      }
    }
    for (int i = 0; i < int(s_.rules.size()); ++i) {
      if (!included_[size_t(i)] || merges_[size_t(i)] > 0) continue;
      const auto it = rows.find(i);
      if (it != rows.end() && it->second.first > it->second.second) continue;
      std::set<int> names = by[i];
      names.insert(mergedBy_[size_t(i)].begin(), mergedBy_[size_t(i)].end());
      if (names.empty()) sharedBy(s_.rules[size_t(i)], names);
      names.erase(i);
      out.redundant.push_back({i, {names.begin(), names.end()}});
    }
    return out;
  }

  size_t unknownCount() const { return unknowns_.size(); }
  // Which slots share a value with `slot`.
  int classOf(size_t slot) const { return classOf_[slot]; }

 private:
  double nx(double x) const { return (x - origin_.x) * scale_; }
  double ny(double y) const { return (y - origin_.y) * scale_; }

  void frame(const Targets* targets) {
    geom2d::Box2 box;
    for (const auto& p : s_.points) box.add(p.at);
    if (targets) {
      for (const auto& t : targets->points) box.add(t.at);
    }
    origin_ = box.empty() ? Vec2{} : box.centre();
    double size = box.diagonal();
    for (const auto& c : s_.curves) size = std::max(size, c.kind == CurveKind::Line ? 0 : 2 * c.radius);
    scale_ = size > 0 ? 1 / size : 1;
  }

  // The values a rule is about.
  std::vector<size_t> slotsOf(const SketchRule& r) const {
    std::vector<size_t> out;
    const auto add = [&](int p) {
      if (p >= 0) out.insert(out.end(), {slotX(p), slotY(p)});
    };
    for (int p : r.p) add(p);
    for (int c : r.c) {
      if (c < 0) continue;
      const SketchCurve& k = s_.curves[size_t(c)];
      if (k.kind == CurveKind::Line) {
        add(k.a), add(k.b);
      } else {
        add(k.centre), add(k.focus);
        out.push_back(slotR(s_, c));
      }
    }
    return out;
  }

  // The rules that make values which `r` relates the same (two ends of a horizontal line).
  void sharedBy(const SketchRule& r, std::set<int>& names) const {
    const auto pair = [&](int a, int b) {
      if (a < 0 || b < 0) return;
      for (auto [i, j] : {std::pair{slotX(a), slotX(b)}, std::pair{slotY(a), slotY(b)}}) {
        if (classOf_[i] != classOf_[j]) continue;
        for (int e : path(int(i), int(j))) names.insert(e);
      }
    };
    pair(r.p[0], r.p[1]);
    for (int c : r.c) {
      if (c >= 0) pair(s_.curves[size_t(c)].a, s_.curves[size_t(c)].b);
    }
  }

  void edge(int a, int b, int rule) {
    edges_[a].push_back({b, rule});
    edges_[b].push_back({a, rule});
  }
  // The rules on the shortest chain of shared values from one slot to another.
  std::vector<int> path(int from, int to) const {
    std::map<int, std::pair<int, int>> came;  // slot -> previous slot, rule
    std::queue<int> todo;
    todo.push(from);
    came[from] = {from, -1};
    while (!todo.empty() && !came.count(to)) {
      const int at = todo.front();
      todo.pop();
      if (at == ground_ && from != ground_) continue;  // two fixed values share nothing by that
      const auto it = edges_.find(at);
      if (it == edges_.end()) continue;
      for (auto [next, rule] : it->second) {
        if (came.try_emplace(next, at, rule).second) todo.push(next);
      }
    }
    std::vector<int> out;
    if (!came.count(to)) return out;
    for (int at = to; at != from; at = came[at].first) {
      if (came[at].second >= 0) out.push_back(came[at].second);
    }
    return out;
  }

  void collect(const std::vector<char>* use, const std::vector<char>* mayMove) {
    const size_t n = slotCount(s_);
    included_.assign(s_.rules.size(), 1);
    if (use) included_ = *use;
    merges_.assign(s_.rules.size(), 0);
    mergedBy_.resize(s_.rules.size());
    frozen_.assign(n, 0);
    used_.assign(n, 1);
    for (size_t c = 0; c < s_.curves.size(); ++c) used_[slotR(s_, int(c))] = s_.curves[c].kind != CurveKind::Line;

    struct Known {
      double value;
      int slot;
    };
    std::vector<std::optional<Known>> known(n);  // by root
    const auto same = [&](double a, double b) { return std::abs(a - b) <= kLengthTolerance + 1e-12 / scale_; };
    const auto clash = [&](int a, int b, int rule) {
      std::set<int> names;
      for (int e : path(a, b)) names.insert(e);
      if (rule >= 0) names.insert(rule);
      if (clash_.empty()) clash_.assign(names.begin(), names.end());
      clashed_ = true;
    };
    const auto join = [&](size_t a, size_t b, int rule) {
      const int ra = classes_.root(int(a)), rb = classes_.root(int(b));
      if (ra == rb) {
        for (int e : path(int(a), int(b))) mergedBy_[size_t(rule)].insert(e);
        return;
      }
      if (known[size_t(ra)] && known[size_t(rb)]) {
        if (!same(known[size_t(ra)]->value, known[size_t(rb)]->value)) {
          edge(int(a), int(b), rule);
          clash(known[size_t(ra)]->slot, known[size_t(rb)]->slot, rule);
          // The two fixed values are part of it.
          for (int sl : {known[size_t(ra)]->slot, known[size_t(rb)]->slot}) {
            for (int e : path(sl, ground_)) clash_.push_back(e);
          }
          return;
        }
        for (int sl : {known[size_t(ra)]->slot, known[size_t(rb)]->slot}) {
          for (int e : path(sl, ground_)) mergedBy_[size_t(rule)].insert(e);
        }
      } else {
        ++merges_[size_t(rule)];
      }
      edge(int(a), int(b), rule);
      const auto keep = known[size_t(ra)] ? known[size_t(ra)] : known[size_t(rb)];
      classes_.join(int(a), int(b));
      known[size_t(classes_.root(int(a)))] = keep;
    };
    const auto fix = [&](size_t slot, double value, int rule) {
      const int r = classes_.root(int(slot));
      if (known[size_t(r)]) {
        if (!same(known[size_t(r)]->value, value)) {
          edge(int(slot), ground_, rule);
          std::set<int> names;
          const int other = known[size_t(r)]->slot;
          for (int e : path(int(slot), other)) names.insert(e);
          for (auto [to, e] : edges_[other]) {
            if (to == ground_ && e >= 0) names.insert(e);
          }
          if (rule >= 0) names.insert(rule);
          if (!clashed_) clash_.assign(names.begin(), names.end());
          clashed_ = true;
        } else if (rule >= 0) {
          for (int e : path(int(slot), ground_)) mergedBy_[size_t(rule)].insert(e);
        }
        return;
      }
      known[size_t(r)] = Known{value, int(slot)};
      edge(int(slot), ground_, rule);
      if (rule >= 0) ++merges_[size_t(rule)];
    };

    for (size_t slot = 0; slot < n; ++slot) {
      if (mayMove && !(*mayMove)[slot] && used_[slot]) {
        frozen_[slot] = 1;
        fix(slot, slotValue(s_, slot), -1);
      }
    }
    for (size_t i = 0; i < s_.points.size(); ++i) {
      if (!s_.points[i].fixed) continue;
      for (size_t slot : {2 * i, 2 * i + 1}) {
        if (!frozen_[slot]) fix(slot, slotValue(s_, slot), -1);
        frozen_[slot] = 1;
      }
    }
    for (size_t c = 0; c < s_.curves.size(); ++c) {
      const size_t slot = slotR(s_, int(c));
      if (!s_.curves[c].fixed || !used_[slot]) continue;
      if (!frozen_[slot]) fix(slot, slotValue(s_, slot), -1);
      frozen_[slot] = 1;
    }
    for (int i = 0; i < int(s_.rules.size()); ++i) {
      if (!included_[size_t(i)]) continue;
      const SketchRule& r = s_.rules[size_t(i)];
      switch (r.rule) {
        case Rule::Coincident:
          join(slotX(r.p[0]), slotX(r.p[1]), i);
          join(slotY(r.p[0]), slotY(r.p[1]), i);
          break;
        case Rule::Horizontal: join(slotY(r.p[0]), slotY(r.p[1]), i); break;
        case Rule::Vertical: join(slotX(r.p[0]), slotX(r.p[1]), i); break;
        case Rule::Equal:
          if (s_.curves[r.c[0]].kind == CurveKind::Circle || s_.curves[r.c[0]].kind == CurveKind::Arc) {
            join(slotR(s_, r.c[0]), slotR(s_, r.c[1]), i);
          }
          break;
        case Rule::FixPoint:
          fix(slotX(r.p[0]), slotValue(s_, slotX(r.p[0])), i);
          fix(slotY(r.p[0]), slotValue(s_, slotY(r.p[0])), i);
          break;
        case Rule::FixRadius: fix(slotR(s_, r.c[0]), s_.curves[r.c[0]].radius, i); break;
        case Rule::Radius: fix(slotR(s_, r.c[0]), r.value, i); break;
        default: break;
      }
    }
    // A line whose ends became one point.
    for (const auto& c : s_.curves) {
      if (c.kind != CurveKind::Line || clashed_) continue;
      const bool x = classes_.root(int(slotX(c.a))) == classes_.root(int(slotX(c.b)));
      const bool y = classes_.root(int(slotY(c.a))) == classes_.root(int(slotY(c.b)));
      if (!x || !y) continue;
      std::set<int> names;
      for (int e : path(int(slotX(c.a)), int(slotX(c.b)))) names.insert(e);
      for (int e : path(int(slotY(c.a)), int(slotY(c.b)))) names.insert(e);
      clash_.assign(names.begin(), names.end());
      clashed_ = true;
    }
    if (clashed_) {
      std::sort(clash_.begin(), clash_.end());
      clash_.erase(std::unique(clash_.begin(), clash_.end()), clash_.end());
      if (clash_.empty()) clash_.push_back(-1);  // only frozen values: still a clash
      return;
    }

    classOf_.resize(n);
    val_.assign(n, 0);
    known_.assign(n, std::nullopt);
    std::vector<int> count(n, 0);
    for (size_t slot = 0; slot < n; ++slot) {
      const int r = classOf_[slot] = classes_.root(int(slot));
      const double v = slotValue(s_, slot);
      const size_t np = 2 * s_.points.size();
      val_[size_t(r)] += slot >= np ? v * scale_ : slot % 2 ? ny(v) : nx(v);
      ++count[size_t(r)];
    }
    for (size_t r = 0; r < n; ++r) {
      if (classOf_[r] != int(r)) continue;
      val_[r] /= count[r];
      if (known[r]) {
        known_[r] = known[r]->value;
        const size_t np = 2 * s_.points.size();
        val_[r] = r >= np ? known[r]->value * scale_ : r % 2 ? ny(known[r]->value) : nx(known[r]->value);
      } else if (used_[r]) {
        unknowns_.push_back(&val_[r]);
      }
    }
  }

  GCS::Point pt(int p) { return {&val_[size_t(classOf_[slotX(p)])], &val_[size_t(classOf_[slotY(p)])]}; }
  double* rad(int c) { return &val_[size_t(classOf_[slotR(s_, c)])]; }
  double* constant(double v) {
    constants_.push_back(v);
    return &constants_.back();
  }
  GCS::Line line(int c) {
    GCS::Line l;
    l.p1 = pt(s_.curves[c].a);
    l.p2 = pt(s_.curves[c].b);
    return l;
  }
  GCS::Circle circle(int c) {
    GCS::Circle o;
    o.center = pt(s_.curves[c].centre);
    o.rad = rad(c);
    return o;
  }
  GCS::Ellipse ellipse(int c) {
    GCS::Ellipse e;
    e.center = pt(s_.curves[c].centre);
    e.focus1 = pt(s_.curves[c].focus);
    e.radmin = rad(c);
    return e;
  }
  std::unique_ptr<GCS::Curve> curve(int c) {
    if (s_.curves[c].kind == CurveKind::Line) return std::make_unique<GCS::Line>(line(c));
    if (s_.curves[c].kind == CurveKind::Ellipse) return std::make_unique<GCS::Ellipse>(ellipse(c));
    return std::make_unique<GCS::Circle>(circle(c));
  }
  std::pair<int, int> key(int p) const { return {classOf_[slotX(p)], classOf_[slotY(p)]}; }

  void pointOnCurve(GCS::Point p, int c, int tag) {
    switch (s_.curves[c].kind) {
      case CurveKind::Line: {
        GCS::Line l = line(c);
        sys_.addConstraintPointOnLine(p, l, tag);
        break;
      }
      case CurveKind::Circle:
      case CurveKind::Arc: {
        GCS::Circle o = circle(c);
        sys_.addConstraintPointOnCircle(p, o, tag);
        break;
      }
      case CurveKind::Ellipse: {
        GCS::Ellipse e = ellipse(c);
        sys_.addConstraintPointOnEllipse(p, e, tag);
        break;
      }
    }
  }

  // Tangent directions at a shared point: 0 or pi, whichever is nearer now.
  void tangentAt(GCS::Point p, int c0, int c1, int tag) {
    const auto a = curve(c0), b = curve(c1);
    const double now = sys_.calculateAngleViaPoint(*a, *b, p);
    sys_.addConstraintAngleViaPoint(*a, *b, p, constant(std::cos(now) >= 0 ? 0 : geom2d::kPi), tag);
  }

  void tangent(const SketchRule& r, int orient, int tag) {
    int c0 = r.c[0], c1 = r.c[1];
    if (s_.curves[c0].kind != CurveKind::Line && s_.curves[c1].kind == CurveKind::Line) std::swap(c0, c1);
    const bool lineFirst = s_.curves[c0].kind == CurveKind::Line;
    const bool e0 = s_.curves[c0].kind == CurveKind::Ellipse, e1 = s_.curves[c1].kind == CurveKind::Ellipse;
    // At a point both curves pass through, "tangent" and "through the point" together would leave
    // the solver no slope to follow (their gradients agree exactly at the solution). There the
    // directions are compared instead.
    for (const auto& k : onCurve_[c0]) {
      if (!onCurve_[c1].count(k)) continue;
      GCS::Point p(&val_[size_t(k.first)], &val_[size_t(k.second)]);
      if (e0 || e1) {
        tangentAt(p, c0, c1, tag);
      } else if (lineFirst) {
        GCS::Line l = line(c0);
        GCS::Point c = pt(s_.curves[c1].centre);
        sys_.addConstraintPerpendicular(l.p1, l.p2, p, c, tag);
      } else {
        GCS::Point a = pt(s_.curves[c0].centre), b = pt(s_.curves[c1].centre);
        sys_.addConstraintPointOnLine(p, a, b, tag);
      }
      return;
    }
    if (lineFirst) {
      GCS::Line l = line(c0);
      if (e1) {
        GCS::Ellipse e = ellipse(c1);
        sys_.addConstraintTangent(l, e, tag);
      } else {
        GCS::Circle c = circle(c1);
        sys_.addConstraintTangent(l, c, orient > 0, tag);
      }
      return;
    }
    if (!e0 && !e1) {
      GCS::Point a = pt(s_.curves[c0].centre), b = pt(s_.curves[c1].centre);
      apart(a, b);
      sys_.addConstraintTangentCircumf(a, b, rad(c0), rad(c1), orient < 0, tag);
      return;
    }
    // An ellipse and a round curve: through a helper point on both.
    const auto centre = [&](int c) { return s_.points[s_.curves[c].centre].at; };
    const Vec2 from = centre(c1), to = centre(c0);
    const int near = e0 ? c0 : c1;
    const SketchCurve& k = s_.curves[near];
    const Vec2 f = s_.points[k.focus].at - s_.points[k.centre].at;
    const double major = std::hypot(norm(f), k.radius);
    const geom2d::Ellipse shape{s_.points[k.centre].at, norm(f) > 0 ? geom2d::unit(f) * major : Vec2{major, 0},
                                std::min(1.0, k.radius / major)};
    const Vec2 guess = geom2d::closest(shape, near == c0 ? from : to).point;
    helpers_.push_back(nx(guess.x));
    double* x = &helpers_.back();
    helpers_.push_back(ny(guess.y));
    double* y = &helpers_.back();
    unknowns_.push_back(x);
    unknowns_.push_back(y);
    GCS::Point p(x, y);
    pointOnCurve(p, c0, tag);
    pointOnCurve(p, c1, tag);
    tangentAt(p, c0, c1, tag);
  }

  void build(const std::vector<int>& orient) {
    // Arcs run through their ends. Tag 0: part of the geometry, never named.
    onCurve_.resize(s_.curves.size());
    for (int c = 0; c < int(s_.curves.size()); ++c) {
      const SketchCurve& k = s_.curves[c];
      if (k.a < 0) continue;
      onCurve_[c].insert({key(k.a), key(k.b)});
      if (k.kind == CurveKind::Line) continue;
      pointOnCurve(pt(k.a), c, 0);
      if (key(k.a) != key(k.b)) pointOnCurve(pt(k.b), c, 0);
    }
    for (size_t i = 0; i < s_.rules.size(); ++i) {
      const SketchRule& r = s_.rules[i];
      if (included_[i] && r.rule == Rule::PointOnCurve) onCurve_[r.c[0]].insert(key(r.p[0]));
    }
    for (int i = 0; i < int(s_.rules.size()); ++i) {
      if (!included_[size_t(i)]) continue;
      const SketchRule& r = s_.rules[size_t(i)];
      const int tag = i + 1, o = orient[size_t(i)];
      switch (r.rule) {
        case Rule::PointOnCurve: {
          // Its own end is on it already.
          const SketchCurve& c = s_.curves[r.c[0]];
          if (c.a >= 0 && (key(r.p[0]) == key(c.a) || key(r.p[0]) == key(c.b))) break;
          if (c.kind != CurveKind::Line) apart(pt(r.p[0]), pt(c.centre));
          pointOnCurve(pt(r.p[0]), r.c[0], tag);
          break;
        }
        case Rule::Parallel: {
          GCS::Line a = line(r.c[0]), b = line(r.c[1]);
          sys_.addConstraintParallel(a, b, tag);
          break;
        }
        case Rule::Perpendicular: {
          GCS::Line a = line(r.c[0]), b = line(r.c[1]);
          sys_.addConstraintPerpendicular(a, b, tag);
          break;
        }
        case Rule::Tangent: tangent(r, o, tag); break;
        case Rule::Equal:
          if (s_.curves[r.c[0]].kind == CurveKind::Line) {
            GCS::Line a = line(r.c[0]), b = line(r.c[1]);
            sys_.addConstraintEqualLength(a, b, tag);
          } else if (s_.curves[r.c[0]].kind == CurveKind::Ellipse) {
            GCS::Ellipse a = ellipse(r.c[0]), b = ellipse(r.c[1]);
            sys_.addConstraintEqualRadii(a, b, tag);
          }
          break;
        case Rule::SymmetricLine: {
          GCS::Point a = pt(r.p[0]), b = pt(r.p[1]);
          GCS::Line l = line(r.c[0]);
          if (key(r.p[0]) == key(r.p[1])) {  // one point: it is its own mirror image on the line
            sys_.addConstraintPointOnLine(a, l, tag);
            break;
          }
          sys_.addConstraintP2PSymmetric(a, b, l, tag);
          break;
        }
        case Rule::SymmetricPoint: {
          GCS::Point a = pt(r.p[0]), b = pt(r.p[1]), m = pt(r.p[2]);
          middle(m, a, b, tag);
          break;
        }
        case Rule::Midpoint: {
          GCS::Point m = pt(r.p[0]);
          GCS::Line l = line(r.c[0]);
          middle(m, l.p1, l.p2, tag);
          break;
        }
        case Rule::Distance: {
          GCS::Point a = pt(r.p[0]), b = pt(r.p[1]);
          apart(b, a);
          sys_.addConstraintP2PDistance(a, b, constant(r.value * scale_), tag);
          break;
        }
        case Rule::DistanceX:
          sys_.addConstraintDifference(pt(r.p[0]).x, pt(r.p[1]).x, constant(o * r.value * scale_), tag);
          break;
        case Rule::DistanceY:
          sys_.addConstraintDifference(pt(r.p[0]).y, pt(r.p[1]).y, constant(o * r.value * scale_), tag);
          break;
        case Rule::DistanceLine: {
          GCS::Point p = pt(r.p[0]);
          GCS::Line l = line(r.c[0]);
          if (r.value == 0) {
            sys_.addConstraintPointOnLine(p, l, tag);
          } else {
            sys_.addConstraintP2LDistance(p, l, constant(r.value * scale_), o > 0, tag);
          }
          break;
        }
        case Rule::Angle: {
          GCS::Line a = line(r.c[0]), b = line(r.c[1]);
          if (r.reversed[0]) std::swap(a.p1, a.p2);
          if (r.reversed[1]) std::swap(b.p1, b.p2);
          sys_.addConstraintL2LAngle(a, b, constant(o * r.value), tag);
          break;
        }
        default: break;  // shared values
      }
    }
  }

  // m is the middle of a and b: 2·m = a + b in each coordinate, which is linear.
  void middle(GCS::Point& m, GCS::Point& a, GCS::Point& b, int tag) {
    for (int axis = 0; axis < 2; ++axis) {
      GCS::VEC_pD v{axis ? m.y : m.x, axis ? a.y : a.x, axis ? b.y : b.x};
      if (v[1] == v[2]) {  // PlaneGCS's gradient counts a shared value only once
        sys_.addConstraintEqual(v[0], v[1], tag);
        continue;
      }
      auto* c = new GCS::ConstraintCenterOfGravity(v, {0.5, 0.5});
      c->setTag(tag);
      c->setDriving(true);
      sys_.addConstraint(c);
    }
  }

  // Two points in the same place have no direction to move apart in: give them one.
  void apart(GCS::Point p, GCS::Point other) {
    if (std::hypot(*p.x - *other.x, *p.y - *other.y) >= 1e-9) return;
    for (double* v : {p.x, p.y, other.x, other.y}) {
      if (std::find(unknowns_.begin(), unknowns_.end(), v) != unknowns_.end() && p.x != other.x) {
        *v += 1e-6;
        return;
      }
    }
  }

  // The unknowns and rules connected to the goals: nothing else moves in a drag.
  void connect() {
    std::unordered_map<double*, std::vector<size_t>> uses;
    for (size_t i = 0; i < rows_.size(); ++i) {
      for (auto [_, p] : rows_[i].params) uses[p].push_back(i);
    }
    std::vector<char> rowSeen(rows_.size(), 0);
    std::vector<double*> todo;
    const auto visit = [&](double* p) {
      if (!index_.count(p) || seekIndex_.count(p)) return;
      seekIndex_[p] = Eigen::Index(seekUnknowns_.size());
      seekUnknowns_.push_back(p);
      todo.push_back(p);
    };
    for (int g : goals_) visit(&val_[size_t(g)]);
    while (!todo.empty()) {
      double* p = todo.back();
      todo.pop_back();
      for (size_t i : uses[p]) {
        if (rowSeen[i]) continue;
        rowSeen[i] = 1;
        seekRows_.push_back(&rows_[i]);
        for (auto [_, q] : rows_[i].params) visit(q);
      }
    }
  }

  // ---- rows: the solver's constraints that involve an unknown
  struct Row {
    GCS::Constraint* c;
    int rule;  // -1: part of the geometry
    std::vector<std::pair<int, double*>> params;
  };
  void index() {
    if (indexed_) return;
    indexed_ = true;
    for (size_t i = 0; i < unknowns_.size(); ++i) index_[unknowns_[i]] = int(i);
    for (GCS::Constraint* c : sys_.constraints()) {
      Row row{c, c->getTag() - 1, {}};
      std::set<double*> seen;
      for (double* p : c->params()) {
        const auto it = index_.find(p);
        if (it != index_.end() && seen.insert(p).second) row.params.push_back({it->second, p});
      }
      rows_.push_back(std::move(row));
    }
  }
  Eigen::MatrixXd jacobian(Eigen::VectorXd* residuals) {
    Eigen::MatrixXd j = Eigen::MatrixXd::Zero(Eigen::Index(rows_.size()), Eigen::Index(unknowns_.size()));
    residuals->resize(Eigen::Index(rows_.size()));
    for (size_t i = 0; i < rows_.size(); ++i) {
      (*residuals)[Eigen::Index(i)] = rows_[i].c->error();
      for (auto [k, p] : rows_[i].params) j(Eigen::Index(i), k) = rows_[i].c->grad(p);
    }
    return j;
  }

  const Sketch s_;
  Vec2 origin_;
  double scale_ = 1;

  Classes classes_;
  int ground_;  // the node "this value is fixed"
  std::unordered_map<int, std::vector<std::pair<int, int>>> edges_;
  std::vector<char> included_, frozen_, used_;
  std::vector<int> merges_;                // per rule: values it alone shares or fixes
  std::vector<std::set<int>> mergedBy_;    // per rule: what already did
  std::vector<int> clash_;
  bool clashed_ = false;

  std::vector<int> classOf_;
  std::vector<double> val_;                      // by class root; scaled
  std::vector<std::optional<double>> known_;     // by class root; in mm
  std::deque<double> constants_, helpers_;
  std::vector<std::set<std::pair<int, int>>> onCurve_;
  GCS::VEC_pD unknowns_;
  GCS::System sys_;
  bool indexed_ = false;
  std::unordered_map<double*, int> index_;
  std::vector<Row> rows_;

  std::vector<int> goals_;  // class roots the targets are about
  std::vector<double*> seekUnknowns_;
  std::unordered_map<double*, Eigen::Index> seekIndex_;
  std::vector<const Row*> seekRows_;
};

// ---------------------------------------------------------------- checks on a solution

bool collapsed(const Sketch& s, double size) {
  for (const auto& c : s.curves) {
    if (c.kind == CurveKind::Line) {
      if (dist(s.points[c.a].at, s.points[c.b].at) <= 1e-9 * std::max(1.0, size)) return true;
    } else if (!(c.radius > 1e-9 * std::max(1.0, size))) {
      return true;
    }
  }
  return false;
}

// Did a step jump to a mirror image? `free` holds the points the user is moving themselves.
bool flipped(const Sketch& a, const Sketch& b, const std::set<int>& free) {
  const auto at = [](const Sketch& s, int p) { return s.points[p].at; };
  std::map<std::pair<double, double>, std::vector<std::pair<int, bool>>> corners;  // where -> line, at its end?
  for (int i = 0; i < int(b.curves.size()); ++i) {
    const SketchCurve& c = b.curves[i];
    if (c.kind == CurveKind::Arc) {
      const auto sweepOf = [&](const Sketch& s) {
        const Vec2 o = at(s, c.centre);
        return geom2d::sweep(geom2d::angleOf(at(s, c.a) - o), geom2d::angleOf(at(s, c.b) - o));
      };
      if (std::abs(sweepOf(a) - sweepOf(b)) > geom2d::kPi) return true;
    }
    if (c.kind != CurveKind::Line) continue;
    const Vec2 d0 = geom2d::unit(at(a, c.b) - at(a, c.a)), d1 = geom2d::unit(at(b, c.b) - at(b, c.a));
    const bool axis = (std::abs(d0.x) < 1e-7 && std::abs(d1.x) < 1e-7) || (std::abs(d0.y) < 1e-7 && std::abs(d1.y) < 1e-7);
    if (axis && dot(d0, d1) < 0 && !(free.count(c.a) && free.count(c.b))) return true;
    for (bool end : {false, true}) {
      const Vec2 p = at(b, end ? c.b : c.a);
      corners[{p.x, p.y}].push_back({i, end});
    }
  }
  if (!free.empty()) return false;  // dragging a free corner through a side is what it looks like
  for (const auto& [_, lines] : corners) {
    for (size_t i = 1; i < lines.size() && lines.size() <= 8; ++i) {
      for (size_t j = 0; j < i; ++j) {
        const auto turn = [&](const Sketch& s) {
          const auto dir = [&](std::pair<int, bool> l) {
            const SketchCurve& c = s.curves[l.first];
            const Vec2 d = geom2d::unit(at(s, c.b) - at(s, c.a));
            return l.second ? -d : d;
          };
          return cross(dir(lines[i]), dir(lines[j]));
        };
        const double t0 = turn(a), t1 = turn(b);
        if (t0 * t1 < 0 && std::abs(t0) > 0.05 && std::abs(t1) > 0.05) return true;
      }
    }
  }
  return false;
}

std::set<int> grabbed(const Targets& t) {
  std::set<int> out;
  for (const auto& p : t.points) out.insert(p.point);
  return out;
}

Solution solutionOf(const Sketch& s, Status st = Status::Solved) {
  Solution out;
  out.status = st;
  for (const auto& p : s.points) out.points.push_back(p.at);
  for (const auto& c : s.curves) out.radii.push_back(c.kind == CurveKind::Line ? 0 : c.radius);
  return out;
}

bool stop(const CancelFn& c) { return c && c(); }

constexpr size_t kFreedomLimit = 1500;  // unknowns; above it everything is solved together

enum class Try { Ok, Flip, Fail };

// One solve from `s`: first moving only what the rules that hold leave free, then everything.
Try attempt(Sketch& s, const std::vector<int>& orient, const Targets& targets, const CancelFn& cancelled,
            std::vector<int>* conflicts) {
  const std::vector<char> hold = holding(s);
  const double size = sizeOf(s);
  const std::set<int> free = grabbed(targets);
  const bool settled = structureHolds(s, size);
  bool flip = false;

  const auto run = [&](Model& m) -> std::optional<Sketch> {
    if (!m.settled()) m.solve(cancelled);
    Sketch r = m.result();
    if (!stop(cancelled) && !holds(r)) {
      m.polish(10);
      r = m.result();
    }
    if (!targets.empty() && !stop(cancelled) && holds(r)) {
      m.seek(targets, cancelled);
      r = m.result();
    }
    if (stop(cancelled) || collapsed(r, size) || !holds(r)) return std::nullopt;
    if (flipped(s, r, free)) {
      flip = true;
      return std::nullopt;
    }
    return r;
  };

  if (settled && std::count(hold.begin(), hold.end(), 1) > 0) {
    Model part(s, orient, &hold, nullptr, nullptr);
    if (part.clash().empty() && part.unknownCount() <= kFreedomLimit) {
      const std::vector<char> mayMove = part.freedom(cancelled).slots;
      Model m(s, orient, nullptr, &mayMove, &targets);
      if (m.clash().empty()) {
        if (auto r = run(m)) {
          s = std::move(*r);
          return Try::Ok;
        }
      }
      if (stop(cancelled)) return Try::Fail;
    }
  }
  Model all(s, orient, nullptr, nullptr, &targets);
  if (!all.clash().empty()) {
    if (conflicts) *conflicts = all.clash();
    return Try::Fail;
  }
  if (auto r = run(all)) {
    s = std::move(*r);
    return Try::Ok;
  }
  if (stop(cancelled)) return Try::Fail;
  if (conflicts && !flip) *conflicts = all.conflicts(cancelled);
  return flip ? Try::Flip : Try::Fail;
}

// Rules that only a shrunk shape could keep together (parallel and perpendicular lines) leave no
// error behind to name them by. So: the smallest set of rules around the broken ones that can't be
// kept, found by leaving out one after another. Empty if there is none among the nearest.
std::vector<int> contradicting(const Sketch& s, const CancelFn& cancelled) {
  constexpr size_t kMost = 40;
  std::set<int> points, curves, set;
  const auto take = [&](int i) {
    set.insert(i);
    for (int p : s.rules[size_t(i)].p) points.insert(p);
    for (int c : s.rules[size_t(i)].c) {
      if (c < 0) continue;
      const SketchCurve& k = s.curves[size_t(c)];
      curves.insert(c);
      for (int p : {k.a, k.b, k.centre, k.focus}) points.insert(p);
    }
    points.erase(-1);
  };
  const auto touches = [&](const SketchRule& r) {
    for (int p : r.p) {
      if (points.count(p)) return true;
    }
    for (int c : r.c) {
      if (c < 0) continue;
      const SketchCurve& k = s.curves[size_t(c)];
      if (curves.count(c)) return true;
      for (int p : {k.a, k.b, k.centre, k.focus}) {
        if (points.count(p)) return true;
      }
    }
    return false;
  };
  const auto fails = [&](const std::set<int>& rules) {
    Sketch part = s;
    part.rules.clear();
    for (int i : rules) part.rules.push_back(s.rules[size_t(i)]);
    return attempt(part, orientations(part), {}, cancelled, nullptr) == Try::Fail && !stop(cancelled);
  };

  for (int i = 0; i < int(s.rules.size()); ++i) {
    if (!holds(s, s.rules[size_t(i)])) take(i);
  }
  while (set.size() <= kMost && !fails(set)) {
    std::vector<int> next;
    for (int i = 0; i < int(s.rules.size()); ++i) {
      if (!set.count(i) && touches(s.rules[size_t(i)])) next.push_back(i);
    }
    if (next.empty() || stop(cancelled)) return {};
    for (int i : next) take(i);
  }
  if (set.size() > kMost) return {};
  for (int i : std::vector<int>(set.begin(), set.end())) {
    std::set<int> less = set;
    less.erase(i);
    if (!less.empty() && fails(less)) set = std::move(less);
  }
  // One rule alone doesn't contradict anything.
  return set.size() > 1 ? std::vector<int>(set.begin(), set.end()) : std::vector<int>{};
}

}  // namespace

Solution solve(const Sketch& input, const Targets& targets, const CancelFn& cancelled) {
  validate(input);
  for (const auto& t : targets.points) {
    if (t.point < 0 || t.point >= int(input.points.size()) || !std::isfinite(t.at.x) || !std::isfinite(t.at.y)) {
      throw Error(ErrorKind::InvalidArgument, "a target is out of range");
    }
  }
  for (const auto& t : targets.radii) {
    if (t.curve < 0 || t.curve >= int(input.curves.size()) || input.curves[t.curve].kind == CurveKind::Line ||
        !(t.radius > 0) || !std::isfinite(t.radius)) {
      throw Error(ErrorKind::InvalidArgument, "a target is out of range");
    }
  }
  if (targets.empty() && holds(input)) return solutionOf(input);

  const std::vector<int> orient = orientations(input);
  Sketch s = input;
  std::vector<int> conflicts;
  try {
    const Try first = attempt(s, orient, targets, cancelled, &conflicts);
    if (stop(cancelled)) return solutionOf(input, Status::Cancelled);
    if (first == Try::Ok) return solutionOf(s);

    // The same change in smaller steps, so that the geometry follows it instead of jumping.
    std::vector<double> from(input.rules.size());
    for (size_t i = 0; i < from.size(); ++i) from[i] = measured(input, input.rules[i]);
    double t = 0, step = 0.25;
    bool flip = first == Try::Flip;
    while (t < 1) {
      const double next = std::min(1.0, t + step);
      Sketch at = s;
      for (size_t i = 0; i < from.size(); ++i) at.rules[i].value = from[i] + (input.rules[i].value - from[i]) * next;
      if (next == 1.0) at.rules = input.rules;
      Targets part = targets;
      for (auto& p : part.points) p.at = input.points[p.point].at + (p.at - input.points[p.point].at) * next;
      for (auto& r : part.radii) {
        const double r0 = input.curves[r.curve].radius;
        r.radius = r0 + (r.radius - r0) * next;
      }
      const Try got = attempt(at, orient, part, cancelled, nullptr);
      if (stop(cancelled)) return solutionOf(input, Status::Cancelled);
      if (got == Try::Ok) {
        s = std::move(at);
        t = next;
        step *= 1.5;
      } else {
        flip = got == Try::Flip;
        step /= 2;
        if (step < 1.0 / 64) break;
      }
    }
    if (t >= 1) return solutionOf(s);
    conflicts.erase(std::remove(conflicts.begin(), conflicts.end(), -1), conflicts.end());
    if (conflicts.empty() && !flip) conflicts = contradicting(input, cancelled);
    if (stop(cancelled)) return solutionOf(input, Status::Cancelled);
    Solution out = solutionOf(input, flip && conflicts.empty() ? Status::Flipped : Status::Conflict);
    out.conflicts = std::move(conflicts);
    return out;
  } catch (const Error& e) {
    if (e.kind() == ErrorKind::Cancelled) return solutionOf(input, Status::Cancelled);
    throw;
  }
}

Analysis analyse(const Sketch& s, const CancelFn& cancelled) {
  validate(s);
  Model m(s, orientations(s), nullptr, nullptr, nullptr);
  Analysis out;
  out.freeX.assign(s.points.size(), 0);
  out.freeY.assign(s.points.size(), 0);
  out.freeRadius.assign(s.curves.size(), 0);
  if (!m.clash().empty()) return out;
  Model::Freedom f = m.freedom(cancelled);
  out.dof = f.dof;
  out.redundant = std::move(f.redundant);
  for (size_t i = 0; i < s.points.size(); ++i) {
    out.freeX[i] = f.slots[2 * i];
    out.freeY[i] = f.slots[2 * i + 1];
  }
  for (size_t i = 0; i < s.curves.size(); ++i) out.freeRadius[i] = f.slots[slotR(s, int(i))];
  return out;
}

// ---------------------------------------------------------------- dragging

struct Drag::Impl {
  Sketch start;
  std::vector<int> orient;
  CancelFn cancelled;
  std::set<int> free;
  std::unique_ptr<Model> model;
  Sketch last;
  Solution best;
};

Drag::Drag(Sketch s, const Targets& grips, const CancelFn& cancelled) : impl_(std::make_unique<Impl>()) {
  validate(s);
  impl_->start = std::move(s);
  impl_->cancelled = cancelled;
  impl_->orient = orientations(impl_->start);
  impl_->free = grabbed(grips);
  impl_->last = impl_->start;
  impl_->best = solutionOf(impl_->start);
  if (!holds(impl_->start)) return;  // nothing to rely on: move() solves in full
  Model all(impl_->start, impl_->orient, nullptr, nullptr, nullptr);
  if (!all.clash().empty() || all.unknownCount() > kFreedomLimit) return;
  const std::vector<char> mayMove = all.freedom(cancelled).slots;
  impl_->model = std::make_unique<Model>(impl_->start, impl_->orient, nullptr, &mayMove, &grips);
  if (!impl_->model->clash().empty()) impl_->model.reset();
}
Drag::~Drag() = default;
Drag::Drag(Drag&&) noexcept = default;
Drag& Drag::operator=(Drag&&) noexcept = default;

const Solution& Drag::move(const Targets& targets) {
  Impl& d = *impl_;
  if (d.model) {
    d.model->seek(targets, d.cancelled);
    Sketch r = d.model->result();
    if (!holds(r)) {
      d.model->polish(3);
      r = d.model->result();
    }
    if (holds(r) && !collapsed(r, sizeOf(r)) && !flipped(d.last, r, d.free)) {
      d.last = r;
      d.best = solutionOf(r);
      return d.best;
    }
  }
  Sketch s = d.last;
  if (attempt(s, d.orient, targets, d.cancelled, nullptr) == Try::Ok) {
    d.last = s;
    d.best = solutionOf(s);
    // Carry on from the good configuration.
    if (d.model) *this = [&] {
      Targets grips = targets;
      Drag next(s, grips, d.cancelled);
      next.impl_->orient = d.orient;
      return next;
    }();
  }
  return impl_->best;
}

}  // namespace aiocad::solver
