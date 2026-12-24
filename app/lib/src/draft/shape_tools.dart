// SPDX-License-Identifier: GPL-3.0-or-later
// Draw tools for shapes beyond lines and circles: ellipses, splines, regular polygons and slots.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import 'auto_rules.dart';
import 'tools.dart';

double _length(Point2 d) => math.sqrt(d.x * d.x + d.y * d.y);
Point2 _left(Point2 d) => Point2(-d.y, d.x);

/// Centre, the end of one axis, then how far it reaches to the side.
class EllipseTool extends DraftTool {
  EllipseTool(super.host);

  PlacedPoint? _centre;
  Point2? _axis; // from the centre

  @override
  DraftToolKind get kind => DraftToolKind.ellipse;
  @override
  String get name => l.toolEllipse;
  @override
  String get prompt => _centre == null ? l.promptCentre : (_axis == null ? l.promptAxisEnd : l.promptOtherAxis);
  @override
  Point2? get lastPoint => _centre?.at;

  /// How far [p] is to the side of the first axis.
  double _aside(Point2 p) {
    final d = p - _centre!.at, a = _axis!;
    return (a.x * d.y - a.y * d.x).abs() / _length(a);
  }

  @override
  void point(Point2 p) {
    final c = _centre;
    if (c == null) {
      _centre = placed(p);
    } else if (_axis == null) {
      if (p == c.at) return;
      _axis = p - c.at;
    } else {
      _commit(_aside(p));
    }
  }

  @override
  void value(double v, Point2 cursor) => _axis == null ? super.value(v, cursor) : _commit(v);

  void _commit(double other) {
    if (!(other > 0)) throw StateError(l.draftRadiusPositive);
    final c = _centre!, a = _axis!, r = _length(a);
    // The entity holds its longer axis.
    final swap = other > r;
    create('ellipse', (id) {
      doc.setPoint(id, 'centre', c.at);
      doc.setPoint(id, 'major', swap ? _left(a) * (other / r) : a);
      doc.setNumber(id, 'ratio', swap ? r / other : other / r);
      keep([c.join(Anchor(id, 'centre'))]);
    });
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final c = _centre?.at, a = _axis;
    if (c == null) return const [];
    if (a == null) return [PreviewLine(c, cursor)];
    final side = _left(a) * (_aside(cursor) / _length(a));
    return [
      PreviewPolyline([
        for (var i = 0; i < 72; ++i) c + a * math.cos(i * math.pi / 36) + side * math.sin(i * math.pi / 36),
      ], closed: true),
      PreviewLine(c, cursor),
    ];
  }
}

/// A smooth cubic curve as a spline entity holds it.
final class SplineShape {
  const SplineShape(this.poles, this.knots);
  final List<Point2> poles;
  final List<double> knots;

  /// Through [through], one after the other and, [closed], back to the first: as smooth as a bent
  /// strip. Points further apart get more of the curve (chord lengths).
  factory SplineShape.through(List<Point2> through, {bool closed = false}) {
    final p = [...through, if (closed) through.first];
    final n = p.length - 1;
    final h = [for (var i = 0; i < n; ++i) _length(p[i + 1] - p[i])];
    final slope = [for (var i = 0; i < n; ++i) (p[i + 1] - p[i]) * (1 / h[i])];
    // The tangents at the points, so that the curvature has no steps (and none at open ends).
    final low = List.filled(n + 1, 0.0), mid = List.filled(n + 1, 0.0), high = List.filled(n + 1, 0.0);
    final right = List.filled(n + 1, const Point2(0, 0));
    for (var i = 1; i < n; ++i) {
      low[i] = h[i];
      mid[i] = 2 * (h[i - 1] + h[i]);
      high[i] = h[i - 1];
      right[i] = (slope[i - 1] * h[i] + slope[i] * h[i - 1]) * 3;
    }
    final List<Point2> t;
    if (closed && n > 1) {
      // The first point is the last one: a ring of n equations, solved around one of them.
      low[0] = h[0];
      mid[0] = 2 * (h[n - 1] + h[0]);
      high[0] = h[n - 1];
      right[0] = (slope[n - 1] * h[0] + slope[0] * h[n - 1]) * 3;
      t = _ring(low.sublist(0, n), mid.sublist(0, n), high.sublist(0, n), right.sublist(0, n));
      t.add(t.first);
    } else {
      mid[0] = 2;
      high[0] = 1;
      right[0] = slope[0] * 3;
      low[n] = 1;
      mid[n] = 2;
      right[n] = slope[n - 1] * 3;
      t = _chain(low, mid, high, right);
    }
    final poles = [p.first], knots = [0.0, 0.0, 0.0, 0.0];
    var at = 0.0;
    for (var i = 0; i < n; ++i) {
      poles.add(p[i] + t[i] * (h[i] / 3));
      poles.add(p[i + 1] - t[i + 1] * (h[i] / 3));
      at += h[i];
      knots.addAll(i == n - 1 ? [at, at, at, at] : [at, at]);
    }
    poles.add(p.last);
    return SplineShape(poles, knots);
  }

  /// With [poles] as its control points: near them, and through the first and the last.
  factory SplineShape.near(List<Point2> poles) {
    final degree = math.min(3, poles.length - 1), inside = poles.length - degree - 1;
    return SplineShape(poles, [
      for (var i = 0; i <= degree; ++i) 0,
      for (var i = 1; i <= inside; ++i) i.toDouble(),
      for (var i = 0; i <= degree; ++i) inside + 1.0,
    ]);
  }

  int get degree => knots.length - poles.length - 1;

  /// Points along it, to draw it with.
  List<Point2> sampled({int perPiece = 12}) {
    final out = [poles.first];
    for (var k = degree; k < poles.length; ++k) {
      final a = knots[k], b = knots[k + 1];
      if (b <= a) continue;
      for (var i = 1; i <= perPiece; ++i) {
        out.add(_at(a + (b - a) * i / perPiece, k));
      }
    }
    return out;
  }

  Point2 _at(double u, int k) {
    final d = [for (var j = 0; j <= degree; ++j) poles[j + k - degree]];
    for (var r = 1; r <= degree; ++r) {
      for (var j = degree; j >= r; --j) {
        final a = knots[j + k - degree], b = knots[j + 1 + k - r];
        final w = b > a ? (u - a) / (b - a) : 0.0;
        d[j] = d[j - 1] * (1 - w) + d[j] * w;
      }
    }
    return d[degree];
  }
}

/// Solves equations that each hold one unknown and its two neighbours.
List<Point2> _chain(List<double> low, List<double> mid, List<double> high, List<Point2> right) {
  final n = mid.length, m = [...mid], r = [...right];
  for (var i = 1; i < n; ++i) {
    final f = low[i] / m[i - 1];
    m[i] -= f * high[i - 1];
    r[i] = r[i] - r[i - 1] * f;
  }
  for (var i = n - 1; i >= 0; --i) {
    r[i] = (i == n - 1 ? r[i] : r[i] - r[i + 1] * high[i]) * (1 / m[i]);
  }
  return r;
}

/// The same in a ring, where the first and the last are neighbours too (Sherman-Morrison).
List<Point2> _ring(List<double> low, List<double> mid, List<double> high, List<Point2> right) {
  final n = mid.length;
  if (n == 2) {
    final a = mid[0], b = low[0] + high[0], c = low[1] + high[1], d = mid[1], det = a * d - b * c;
    return [(right[0] * d - right[1] * b) * (1 / det), (right[1] * a - right[0] * c) * (1 / det)];
  }
  final corner = low[0], other = high[n - 1], g = -mid[0];
  final m = [...mid];
  m[0] -= g;
  m[n - 1] -= corner * other / g;
  final x = _chain(low, m, high, right);
  final z = _chain(low, m, high, [
    for (var i = 0; i < n; ++i) Point2(i == 0 ? g : (i == n - 1 ? other : 0), 0),
  ]);
  final f = corner / g, down = 1 + z[0].x + f * z[n - 1].x;
  final by = (x[0] + x[n - 1] * f) * (1 / down);
  return [for (var i = 0; i < n; ++i) x[i] - by * z[i].x];
}

/// A smooth curve through the points given, or near them.
class SplineTool extends DraftTool {
  SplineTool(super.host);

  final _points = <PlacedPoint>[];
  bool _near = false;

  @override
  DraftToolKind get kind => DraftToolKind.spline;
  @override
  String get name => l.toolSpline;
  @override
  String get prompt => _points.isEmpty ? l.promptFirstPoint : l.promptNextPointOrEnter;
  @override
  List<ToolOption> get options => [
    if (_points.isEmpty) _near ? ToolOption('Through', l.optionThrough) : ToolOption('Near', l.optionNear),
    if (_points.length >= 3 && !_near) ToolOption('Close', l.optionClose),
    if (_points.isNotEmpty) ToolOption('Undo', l.optionUndo),
  ];
  @override
  Point2? get lastPoint => _points.isEmpty ? null : _points.last.at;

  @override
  void point(Point2 p) {
    if (_points.isNotEmpty && p == _points.last.at) return;
    if (_points.length >= 1000) throw StateError(l.draftTooManyPoints);
    _points.add(placed(p));
  }

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      switch (o.keyword) {
        case 'Near' || 'Through':
          _near = !_near;
        case 'Undo':
          _points.removeLast();
        default:
          if (_points.last.at == _points.first.at) _points.removeLast();
          _commit(closed: true);
      }
      return true;
    }
    return false;
  }

  void _commit({required bool closed}) {
    if (_points.length >= 2) {
      final at = [for (final p in _points) p.at];
      final s = _near ? SplineShape.near(at) : SplineShape.through(at, closed: closed);
      create('spline', (id) {
        doc.setInt(id, 'degree', s.degree);
        doc.setNumbers(id, 'knots', s.knots);
        doc.setPoints(id, 'poles', [for (final p in s.poles) PointW(p.x, p.y, 1)]);
        if (closed) doc.setBool(id, 'closed', true);
        if (!closed && at.first != at.last) keep([_points.first.join(Anchor(id, 'start')), _points.last.join(Anchor(id, 'end'))]);
      });
    }
    finish();
  }

  @override
  void enter() => _commit(closed: false);

  @override
  List<Preview> preview(Point2 cursor) {
    if (_points.isEmpty) return const [];
    final at = [for (final p in _points) p.at, if (cursor != _points.last.at) cursor];
    if (at.length < 2) return const [];
    return [
      PreviewPolyline((_near ? SplineShape.near(at) : SplineShape.through(at)).sampled()),
      if (_near) PreviewPolyline(at),
    ];
  }
}

/// A regular polygon: how many sides, its centre, and a corner or the middle of a side.
class PolygonTool extends DraftTool {
  PolygonTool(super.host);

  static int _sides = 6; // as the last one
  bool _counted = false, _flat = false;
  PlacedPoint? _centre;

  @override
  DraftToolKind get kind => DraftToolKind.polygon;
  @override
  String get name => l.toolPolygon;
  @override
  String get prompt => !_counted
      ? l.promptSides(_sides)
      : (_centre == null ? l.promptCentre : (_flat ? l.promptSideMiddle : l.promptCorner));
  @override
  List<ToolOption> get options => [
    if (_centre != null) _flat ? ToolOption('Corner', l.optionToCorner) : ToolOption('Side', l.optionToSide),
  ];
  @override
  Point2? get lastPoint => _centre?.at;
  @override
  ExprExpect get valueExpect => _counted ? ExprExpect.length : ExprExpect.number;

  @override
  void enter() => _counted ? finish() : _counted = true;

  @override
  void value(double v, Point2 cursor) {
    if (_counted) return super.value(v, cursor);
    if (v != v.roundToDouble() || v < 3 || v > 1000) throw StateError(l.draftSides);
    _sides = v.toInt();
    _counted = true;
  }

  @override
  void point(Point2 p) {
    _counted = true; // as many as shown
    final c = _centre;
    if (c == null) {
      _centre = placed(p);
      return;
    }
    if (p == c.at) return;
    create('polyline', (id) {
      doc.setPoints(id, 'vertices', [for (final q in _corners(p)) PointW(q.x, q.y)]);
      doc.setBool(id, 'closed', true);
    });
    finish();
  }

  List<Point2> _corners(Point2 p) {
    final c = _centre!.at, d = p - c, half = math.pi / _sides;
    final r = _length(d) / (_flat ? math.cos(half) : 1), from = math.atan2(d.y, d.x) - (_flat ? half : 0);
    return [
      for (var i = 0; i < _sides; ++i)
        c + Point2(math.cos(from + 2 * half * i), math.sin(from + 2 * half * i)) * r,
    ];
  }

  @override
  bool option(String text) {
    if (!options.any((o) => o.matches(text))) return false;
    _flat = !_flat;
    return true;
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final c = _centre?.at;
    if (c == null || cursor == c) return const [];
    return [PreviewPolyline(_corners(cursor), closed: true), PreviewLine(c, cursor)];
  }
}

/// A long hole: the middles of its two round ends, then its radius.
class SlotTool extends DraftTool {
  SlotTool(super.host);

  PlacedPoint? _a, _b;

  @override
  DraftToolKind get kind => DraftToolKind.slot;
  @override
  String get name => l.toolSlot;
  @override
  String get prompt => _a == null ? l.promptSlotFirst : (_b == null ? l.promptSlotSecond : l.promptRadius);
  @override
  Point2? get lastPoint => (_b ?? _a)?.at;

  @override
  void point(Point2 p) {
    final a = _a;
    if (a == null) {
      _a = placed(p);
    } else if (_b == null) {
      if (p != a.at) _b = placed(p);
    } else {
      _commit(_aside(p));
    }
  }

  /// How far [p] is from the line between the middles.
  double _aside(Point2 p) {
    final a = _a!.at, d = _b!.at - a, f = p - a;
    final t = ((d.x * f.x + d.y * f.y) / (d.x * d.x + d.y * d.y)).clamp(0.0, 1.0);
    return _length(f - d * t);
  }

  List<PointW> _outline(double r) {
    final a = _a!.at, b = _b!.at, side = _left(b - a) * (r / _length(b - a));
    PointW at(Point2 p, double bulge) => PointW(p.x, p.y, bulge);
    return [at(a - side, 0), at(b - side, 1), at(b + side, 0), at(a + side, 1)];
  }

  @override
  void value(double v, Point2 cursor) => _b == null ? super.value(v, cursor) : _commit(v);

  void _commit(double r) {
    if (!(r > 0)) throw StateError(l.draftRadiusPositive);
    create('polyline', (id) {
      doc.setPoints(id, 'vertices', _outline(r));
      doc.setBool(id, 'closed', true);
      RuleSuggestion both(String kind, String a, String b) => RuleSuggestion(kind, [
        [Anchor(id, a), Anchor(id, b)],
      ]);
      keep([
        for (final (a, b) in [('s0', 's1'), ('s1', 's2'), ('s2', 's3'), ('s3', 's0')]) both('tangent', a, b),
        both('equal', 's1', 's3'),
      ]);
    });
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final a = _a?.at, b = _b?.at;
    if (a == null) return const [];
    if (b == null) return [PreviewLine(a, cursor)];
    final r = _aside(cursor), o = [for (final p in _outline(r)) Point2(p.x, p.y)];
    if (r == 0) return [PreviewLine(a, b)];
    final from = math.atan2(o[1].y - b.y, o[1].x - b.x);
    return [
      PreviewLine(o[0], o[1]),
      PreviewArc(b, r, from, math.pi),
      PreviewLine(o[2], o[3]),
      PreviewArc(a, r, from + math.pi, math.pi),
    ];
  }
}
