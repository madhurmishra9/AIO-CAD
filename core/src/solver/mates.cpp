// SPDX-License-Identifier: GPL-3.0-or-later
#include "solver/mates.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <optional>

#include <Eigen/Dense>

namespace aiocad::solver {

namespace {

using Vec = Eigen::Vector3d;
using Mat = Eigen::MatrixXd;
using Quat = Eigen::Quaterniond;

Vec vec(const V3& v) { return {v[0], v[1], v[2]}; }
V3 arr(const Vec& v) { return {v.x(), v.y(), v.z()}; }
Quat quat(const Place& p) { return Quat(p.turn[3], p.turn[0], p.turn[1], p.turn[2]); }

Place placeOf(const Quat& q, const Vec& at) {
  const Quat n = q.normalized();
  return {arr(at), {n.x(), n.y(), n.z(), n.w()}};
}

Eigen::Matrix3d skew(const Vec& v) {
  Eigen::Matrix3d m;
  m << 0, -v.z(), v.y(), v.z(), 0, -v.x(), -v.y(), v.x(), 0;
  return m;
}

// Which way the second direction goes, seen along the first.
double sense(const Mate& m) { return (m.kind == Mate::Kind::Against) != m.flip ? -1 : 1; }

// A mate as six numbers that are all 0 when it holds: the directions, then the points.
constexpr int kRows = 6;
Eigen::Matrix<double, kRows, 1> residual(const Mate& m, const Place& a, const Place& b, double size) {
  const Vec d1 = quat(a) * vec(m.a.direction), d2 = quat(b) * vec(m.b.direction);
  const Vec apart = vec(toWorld(b, m.b.point)) - vec(toWorld(a, m.a.point));
  Eigen::Matrix<double, kRows, 1> r;
  r.head<3>() = size * (d1 - sense(m) * d2);
  if (m.kind == Mate::Kind::Axis) r.tail<3>() = apart.cross(d1);
  else r.tail<3>() = Vec(apart.dot(d1) - m.offset, 0, 0);
  return r;
}

// Some of the parts, those that may move, with the mates on them.
class Group {
 public:
  Group(std::vector<Place>& places, const std::vector<MatePart>& parts, const std::vector<Mate>& mates, double size,
        Progress* progress)
      : places_(places), parts_(parts), mates_(mates), size_(size), progress_(progress) {}

  std::vector<size_t> on;  // the mates that count
  struct Pull {
    size_t part = 0;
    V3 point{}, to{};
  };
  // Weaker than the mates, and it rather shifts parts than turns them.
  std::optional<Pull> pull;

  // Moves the parts until the mates hold as well as they can together. Do they?
  bool solve() {
    index();
    if (!pull && worst() < strict()) return true;
    double r2 = residuals().squaredNorm();
    double damping = 1e-3;
    for (int step = 0; step < 100; ++step) {
      checkCancel(progress_);
      const Mat j = jacobian();
      const Eigen::VectorXd r = residuals();
      bool better = false;
      for (int attempt = 0; attempt < 12 && !better; ++attempt) {
        // Least squares with a price on moving, which falls as the mates come to hold: among the
        // ways to make them, the one that moves least, in the end.
        const Eigen::Index n = j.cols();
        Mat all(j.rows() + n, n);
        all.topRows(j.rows()) = j;
        all.bottomRows(n) = (std::sqrt(damping) * price_).asDiagonal();
        Eigen::VectorXd rhs = Eigen::VectorXd::Zero(j.rows() + n);
        rhs.head(j.rows()) = -r;
        const Eigen::VectorXd dx = all.householderQr().solve(rhs);
        const std::vector<Place> before = places_;
        move(dx);
        const double now = residuals().squaredNorm();
        if (std::isfinite(now) && now < r2) {
          better = true;
          const bool done = now > 0.999999 * r2 || (!pull && worst() < strict() * 1e-3);
          r2 = now;
          damping = std::max(damping * 0.05, 1e-14);
          if (done) return worst() < loose();
        } else {
          places_ = before;
          damping *= 10;
        }
      }
      if (!better) break;
    }
    return worst() < loose();
  }

  // Puts the second part of a mate where that mate holds (or the first), if it may move.
  bool put(size_t mate, bool second) {
    const Mate& m = mates_[mate];
    const MateSide &still = second ? m.a : m.b, &side = second ? m.b : m.a;
    if (parts_[side.part].fixed) return false;
    Place& p = places_[side.part];
    const Vec to = sense(m) * (quat(places_[still.part]) * vec(still.direction)), from = quat(p) * vec(side.direction);
    const Vec pivot = vec(toWorld(p, side.point));
    const Quat q = Quat::FromTwoVectors(from, to);  // half a turn about some axis if they are opposed
    const Vec at = pivot + q * (vec(p.at) - pivot);
    p = placeOf(q * quat(p), at);
    const Vec normal = quat(places_[m.a.part]) * vec(m.a.direction);
    const Vec apart = vec(toWorld(places_[m.b.part], m.b.point)) - vec(toWorld(places_[m.a.part], m.a.point));
    const Vec wrong = m.kind == Mate::Kind::Axis ? Vec(apart - apart.dot(normal) * normal) : Vec((apart.dot(normal) - m.offset) * normal);
    p.at = arr(vec(p.at) + (second ? -wrong : wrong));
    return true;
  }

  // In how many ways each part can move without any mate giving way.
  void freedom(std::vector<int>& out) {
    index();
    const Eigen::Index n = Eigen::Index(6 * moving_.size());
    if (n == 0) return;
    checkCancel(progress_);
    Mat j = jacobian();
    // Turns as what they move at `size`.
    for (Eigen::Index k = 0; k < n; ++k) j.col(k) /= k % 6 < 3 ? 1 : size_;
    const Eigen::SelfAdjointEigenSolver<Mat> e(j.transpose() * j);
    const double top = std::max(e.eigenvalues()(n - 1), 1.0);
    Eigen::Index loose = 0;
    while (loose < n && e.eigenvalues()(loose) < 1e-10 * top) ++loose;
    for (size_t k = 0; k < moving_.size(); ++k) {
      if (loose == 0) {
        out[moving_[k]] = 0;
        continue;
      }
      Eigen::JacobiSVD<Mat> own(e.eigenvectors().block(Eigen::Index(6 * k), 0, 6, loose));
      out[moving_[k]] = int((own.singularValues().array() > 1e-5).count());
    }
  }

  double strict() const { return std::max(1e-6, 1e-10 * size_); }
  // Holes that are a little off, as rounded sizes leave them, still fit.
  double loose() const { return std::max(1e-4, 1e-8 * size_); }
  double worst() const {
    double w = 0;
    for (size_t m : on) w = std::max(w, misfit(mates_[m], places_[mates_[m].a.part], places_[mates_[m].b.part], size_));
    return w;
  }

 private:
  void index() {
    moving_.clear();
    slot_.clear();
    std::map<size_t, std::pair<Vec, int>> middle;
    for (size_t m : on) {
      for (const MateSide* s : {&mates_[m].a, &mates_[m].b}) {
        if (parts_[s->part].fixed) continue;
        if (slot_.emplace(s->part, moving_.size()).second) moving_.push_back(s->part);
        auto& [sum, n] = middle.try_emplace(s->part, Vec::Zero(), 0).first->second;
        sum += vec(s->point), ++n;
      }
    }
    price_.resize(Eigen::Index(6 * moving_.size()));
    pivot_.clear();
    for (size_t k = 0; k < moving_.size(); ++k) {
      const auto& [sum, n] = middle.at(moving_[k]);
      pivot_.push_back(sum / n);  // they turn about the middle of what holds them
      const double w = parts_[moving_[k]].held ? 100 : 1;
      price_.segment(Eigen::Index(6 * k), 3).setConstant(w);
      price_.segment(Eigen::Index(6 * k) + 3, 3).setConstant(w * size_ * (pull ? 30 : 1));
    }
  }

  static constexpr double kPull = 0.02;
  Eigen::Index rows() const { return Eigen::Index(kRows * on.size()) + (pull ? 3 : 0); }

  Eigen::VectorXd residuals() const {
    Eigen::VectorXd r(rows());
    for (size_t i = 0; i < on.size(); ++i) {
      const Mate& m = mates_[on[i]];
      r.segment<kRows>(Eigen::Index(kRows * i)) = residual(m, places_[m.a.part], places_[m.b.part], size_);
    }
    if (pull) r.tail<3>() = kPull * (vec(toWorld(places_[pull->part], pull->point)) - vec(pull->to));
    return r;
  }

  Mat jacobian() const {
    Mat j = Mat::Zero(rows(), Eigen::Index(6 * moving_.size()));
    if (const auto slot = pull ? slot_.find(pull->part) : slot_.end(); slot != slot_.end()) {
      const Place& p = places_[pull->part];
      const Vec arm = vec(toWorld(p, pull->point)) - vec(toWorld(p, arr(pivot_[slot->second])));
      j.block<3, 3>(rows() - 3, Eigen::Index(6 * slot->second)) = kPull * Eigen::Matrix3d::Identity();
      j.block<3, 3>(rows() - 3, Eigen::Index(6 * slot->second) + 3) = -kPull * skew(arm);
    }
    for (size_t i = 0; i < on.size(); ++i) {
      const Mate& m = mates_[on[i]];
      const Place &a = places_[m.a.part], &b = places_[m.b.part];
      const Vec d1 = quat(a) * vec(m.a.direction), d2 = quat(b) * vec(m.b.direction);
      const Vec p1 = vec(toWorld(a, m.a.point)), p2 = vec(toWorld(b, m.b.point)), apart = p2 - p1;
      for (const bool second : {false, true}) {
        const size_t part = second ? m.b.part : m.a.part;
        const auto slot = slot_.find(part);
        if (slot == slot_.end()) continue;
        // Moved by t and turned by w about the pivot c: dp = t + w x (p - c), dd = w x d.
        const Vec c = vec(toWorld(places_[part], arr(pivot_[slot->second])));
        const Eigen::Matrix3d arm = -skew((second ? p2 : p1) - c), turn = -skew(second ? d2 : d1);
        auto at = j.block<kRows, 6>(Eigen::Index(kRows * i), Eigen::Index(6 * slot->second));
        at.block<3, 3>(0, 3) += (second ? -sense(m) : 1.0) * size_ * turn;
        const double sign = second ? 1 : -1;
        if (m.kind == Mate::Kind::Axis) {
          // d(apart x d1) = d(apart) x d1 + apart x d(d1)
          const Eigen::Matrix3d by = -skew(d1);
          at.block<3, 3>(3, 0) += sign * by;
          at.block<3, 3>(3, 3) += sign * by * arm;
          if (!second) at.block<3, 3>(3, 3) += skew(apart) * turn;
        } else {
          at.block<1, 3>(3, 0) += sign * d1.transpose();
          at.block<1, 3>(3, 3) += sign * d1.transpose() * arm;
          if (!second) at.block<1, 3>(3, 3) += apart.transpose() * turn;
        }
      }
    }
    return j;
  }

  void move(const Eigen::VectorXd& dx) {
    for (size_t k = 0; k < moving_.size(); ++k) {
      Place& p = places_[moving_[k]];
      const Vec t = dx.segment<3>(Eigen::Index(6 * k)), w = dx.segment<3>(Eigen::Index(6 * k) + 3);
      const double angle = w.norm();
      const Quat q = angle > 0 ? Quat(Eigen::AngleAxisd(std::min(angle, 1.0), Vec(w / angle))) : Quat::Identity();
      const Vec c = vec(toWorld(p, arr(pivot_[k])));
      p = placeOf(q * quat(p), c + t + q * (vec(p.at) - c));
    }
  }

  std::vector<Place>& places_;
  const std::vector<MatePart>& parts_;
  const std::vector<Mate>& mates_;
  const double size_;
  Progress* const progress_;
  std::vector<size_t> moving_;
  std::map<size_t, size_t> slot_;
  std::vector<Vec> pivot_;
  Eigen::VectorXd price_;
};

bool alike(const Place& a, const Place& b, double size) {
  double way = 0, turn = 0;
  for (size_t k = 0; k < 3; ++k) way = std::max(way, std::abs(a.at[k] - b.at[k]));
  for (size_t k = 0; k < 4; ++k) turn = std::max(turn, std::abs(a.turn[k] - b.turn[k]));
  return way < 1e-7 && turn * size < 1e-7;
}

}  // namespace

V3 toWorld(const Place& p, const V3& point) { return arr(quat(p) * vec(point) + vec(p.at)); }
V3 turned(const Place& p, const V3& direction) { return arr(quat(p) * vec(direction)); }

double misfit(const Mate& mate, const Place& a, const Place& b, double size) { return residual(mate, a, b, size).cwiseAbs().maxCoeff(); }

std::vector<Place> pull(const std::vector<MatePart>& parts, const std::vector<Mate>& mates, size_t part, const V3& point,
                        const V3& to, double size, Progress* progress) {
  size = std::max(size, 1e-3);
  std::vector<Place> places;
  for (const MatePart& p : parts) places.push_back(p.place);
  if (parts[part].fixed) return places;
  // What hangs together with it.
  std::vector<bool> with(parts.size());
  with[part] = true;
  std::vector<size_t> on;
  for (size_t before = 0;;) {
    on.clear();
    for (size_t i = 0; i < mates.size(); ++i) {
      const size_t a = mates[i].a.part, b = mates[i].b.part;
      if (!(with[a] && !parts[a].fixed) && !(with[b] && !parts[b].fixed)) continue;
      on.push_back(i);
      with[a] = with[b] = true;
    }
    if (on.size() == before) break;
    before = on.size();
  }
  if (on.empty()) {
    Place& p = places[part];
    p.at = arr(vec(p.at) + vec(to) - vec(toWorld(p, point)));
    return places;
  }
  Group g(places, parts, mates, size, progress);
  g.on = std::move(on);
  if (!g.solve()) return places;
  const std::vector<Place> before = places;
  g.pull = Group::Pull{part, point, to};
  g.solve();
  g.pull.reset();
  if (!g.solve()) places = before;
  return places;
}

Assembled assemble(const std::vector<MatePart>& parts, const std::vector<Mate>& mates, double size, Progress* progress) {
  size = std::max(size, 1e-3);
  Assembled out;
  for (const MatePart& p : parts) {
    out.places.push_back(p.place);
    out.freedom.push_back(p.fixed ? 0 : 6);
  }
  out.holds.assign(mates.size(), true);
  // Parts that mates connect, not through fixed ones, are solved together.
  std::vector<size_t> up(parts.size());
  std::iota(up.begin(), up.end(), size_t(0));
  const auto root = [&](size_t i) {
    while (up[i] != i) i = up[i] = up[up[i]];
    return i;
  };
  for (const Mate& m : mates) {
    if (!parts[m.a.part].fixed && !parts[m.b.part].fixed) up[root(m.a.part)] = root(m.b.part);
  }
  std::map<size_t, std::vector<size_t>> groups;
  for (size_t i = 0; i < mates.size(); ++i) {
    const Mate& m = mates[i];
    const bool a = parts[m.a.part].fixed, b = parts[m.b.part].fixed;
    if (a && b) out.holds[i] = misfit(m, parts[m.a.part].place, parts[m.b.part].place, size) < std::max(1e-4, 1e-8 * size);
    else groups[root(a ? m.b.part : m.a.part)].push_back(i);
  }
  for (auto& [_, all] : groups) {
    Group g(out.places, parts, mates, size, progress);
    g.on = all;
    std::vector<Place> good = out.places;
    if (!g.solve()) {
      // One after the other, to find those that can't hold with the ones before them.
      out.places = good;
      g.on.clear();
      for (const size_t m : all) {
        g.on.push_back(m);
        bool holds = g.solve();
        for (const bool second : {true, false}) {
          if (holds) break;
          out.places = good;
          holds = g.put(m, second) && g.solve();
        }
        if (holds) {
          good = out.places;
        } else {
          out.places = good;
          out.holds[m] = false;
          g.on.pop_back();
        }
      }
    }
    if (g.on.size() > 150) {
      for (const size_t m : all) {
        for (const size_t p : {mates[m].a.part, mates[m].b.part}) out.freedom[p] = parts[p].fixed ? 0 : -1;
      }
      continue;
    }
    g.freedom(out.freedom);
  }
  for (size_t i = 0; i < parts.size(); ++i) {
    if (alike(out.places[i], parts[i].place, size)) out.places[i] = parts[i].place;
  }
  return out;
}

}  // namespace aiocad::solver
