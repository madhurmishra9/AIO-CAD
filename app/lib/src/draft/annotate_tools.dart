// SPDX-License-Identifier: GPL-3.0-or-later
// Annotate and Measure tools: the five dimension kinds (core/src/draw2d/dimension.h has their
// definition points) and Measure (distance, angle, area and perimeter). Dimensions are one
// transaction each; Measure changes nothing. dim_tools.dart attaches them to objects.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../model/units.dart';
import 'tools.dart';

double _len(Point2 v) => math.sqrt(v.x * v.x + v.y * v.y);
double _dot(Point2 a, Point2 b) => a.x * b.x + a.y * b.y;
double _cross(Point2 a, Point2 b) => a.x * b.y - a.y * b.x;
Point2 _perp(Point2 v) => Point2(-v.y, v.x);
Point2 _unit(Point2 v) {
  final l = _len(v);
  return l == 0 ? const Point2(0, 0) : v * (1 / l);
}

Point2 _polar(double a, [double r = 1]) => Point2(r * math.cos(a), r * math.sin(a));

/// Where the infinite lines through a0→a1 and b0→b1 cross; null if parallel.
Point2? lineIntersection(Point2 a0, Point2 a1, Point2 b0, Point2 b1) {
  final da = a1 - a0, db = b1 - b0;
  final den = _cross(da, db);
  if (den.abs() < 1e-12 * _len(da) * _len(db)) return null;
  return a0 + da * (_cross(b0 - a0, db) / den);
}

/// Area (mm², ≥ 0) and perimeter (mm) of a closed outline of vertices with bulges.
({double area, double perimeter}) outlineMeasure(List<PointW> v) {
  var area = 0.0, perimeter = 0.0;
  for (var i = 0; i < v.length; ++i) {
    final a = v[i], b = v[(i + 1) % v.length];
    area += (a.x * b.y - b.x * a.y) / 2;
    final chord = math.sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
    if (a.w == 0 || chord == 0) {
      perimeter += chord;
      continue;
    }
    final theta = 4 * math.atan(a.w); // signed sweep
    final r = chord / (2 * math.sin(theta.abs() / 2));
    area += r * r / 2 * (theta - math.sin(theta));
    perimeter += r * theta.abs();
  }
  return (area: area.abs(), perimeter: perimeter);
}

String _deg(double radians) => formatDegrees(radians * 180 / math.pi);

/// Linear (horizontal or vertical, chosen by where the dimension line goes, or locked by an
/// option) and aligned dimensions: two points, or Enter and a line; then the dimension line.
class LinearDimTool extends DimTool {
  LinearDimTool(super.host, {required this.aligned, super.driving});

  /// The driving dimension from [a] to [b] on [anchors], placed next.
  LinearDimTool.between(super.host, List<Anchor> anchors, Point2 a, Point2 b)
    : aligned = true,
      _p0 = a,
      _p1 = b,
      super(driving: true) {
    _anchors.addAll(anchors);
  }

  /// The driving distance between two parallel lines.
  LinearDimTool.betweenLines(super.host, LineAnchor from, LineAnchor to)
    : aligned = true,
      _lines = (from, to),
      super(driving: true) {
    _nearestEnd(from.a);
  }

  /// Between lines: from the end of the first one nearest [at], so that the dimension's own lines
  /// don't run along the drawing.
  void _nearestEnd(Point2 at) {
    final lines = _lines;
    if (lines == null) return;
    final (from, to) = lines;
    final start = _dot(at - from.a, from.b - from.a) * 2 <= _dot(from.b - from.a, from.b - from.a);
    _p0 = start ? from.a : from.b;
    _p1 = footOn(_p0!, to);
    _anchors
      ..clear()
      ..addAll([Anchor(from.anchor.id, start ? 'start' : 'end'), to.anchor]);
  }

  (LineAnchor, LineAnchor)? _lines;
  final bool aligned;
  Point2? _p0, _p1;
  final _anchors = <Anchor?>[]; // one per point, or the line
  bool _picking = false;
  double? _lock; // linear: 0 or 90 when locked by an option

  @override
  DraftToolKind get kind => aligned
      ? (driving ? DraftToolKind.driveAligned : DraftToolKind.dimAligned)
      : (driving ? DraftToolKind.driveLinear : DraftToolKind.dimLinear);
  @override
  String get name => aligned ? l.toolDimAligned : l.toolDimLinear;
  @override
  String get prompt => _picking
      ? l.promptDimObject
      : _p0 == null
      ? l.promptDimFirst
      : _p1 == null
      ? l.promptDimSecond
      : l.promptDimLocation;
  @override
  List<ToolOption> get options => [
    if (!aligned && _p1 != null) ...[
      ToolOption('Horizontal', l.optionHorizontal),
      ToolOption('Vertical', l.optionVertical),
    ],
    ...super.options,
  ];
  @override
  Point2? get lastPoint => _p1 ?? _p0;
  @override
  bool get picksEntity => _picking;

  @override
  bool option(String text) {
    for (final o in options) {
      if (o.keyword == 'Reference' || !o.matches(text)) continue;
      _lock = o.keyword == 'Horizontal' ? 0 : 90;
      return true;
    }
    return super.option(text);
  }

  @override
  void enter() {
    // Enter at the first prompt: pick a line instead (AutoCAD's <select object>).
    if (_p0 == null && !_picking) {
      _picking = true;
      return;
    }
    finish();
  }

  @override
  void pickEntity(int id, Point2 at) {
    final line = lineAnchorAt(doc, id, at);
    if (line == null) throw StateError(l.draftPickLine);
    _p0 = line.a;
    _p1 = line.b;
    _anchors
      ..clear()
      ..add(line.anchor);
    _picking = false;
  }

  /// The dimension line's direction for a location: aligned follows the points; linear is
  /// horizontal when the location is above or below them, vertical when beside them.
  double _rotation(Point2 at) {
    final a = _p0!, b = _p1!;
    if (aligned) return math.atan2(b.y - a.y, b.x - a.x);
    if (_lock != null) return _lock! * math.pi / 180;
    final minX = math.min(a.x, b.x), maxX = math.max(a.x, b.x);
    final minY = math.min(a.y, b.y), maxY = math.max(a.y, b.y);
    final outX = at.x < minX ? minX - at.x : (at.x > maxX ? at.x - maxX : 0.0);
    final outY = at.y < minY ? minY - at.y : (at.y > maxY ? at.y - maxY : 0.0);
    return outY >= outX ? 0 : math.pi / 2;
  }

  @override
  void point(Point2 p) {
    if (_picking) return;
    if (_p1 != null) return place(p, drive: driving);
    final anchor = anchorOf(doc, snap);
    if (driving && anchor == null) throw StateError(l.dimNeedsObjects);
    if (_p0 == null) {
      _p0 = p;
    } else {
      if (p == _p0) throw StateError(l.draftSamePoint);
      _p1 = p;
    }
    _anchors.add(anchor);
  }

  /// At the location step, a number is the dimension line's distance from the points, on the
  /// cursor's side.
  @override
  void value(double v, Point2 cursor) {
    if (_p1 == null) return super.value(v, cursor);
    final a = _p0!, b = _p1!;
    final u = _polar(_rotation(cursor));
    final n = _perp(u);
    // Offsets along the normal, measured from the first point.
    final db = _dot(b - a, n), dc = _dot(cursor - a, n);
    final edge = dc >= db / 2 ? math.max(0.0, db) + v : math.min(0.0, db) - v;
    place(a + n * edge + u * _dot(cursor - a, u), drive: driving);
  }

  @override
  void place(Point2 at, {required bool drive}) {
    _nearestEnd(at);
    final rot = _rotation(at);
    final a = _p0!, b = _p1!;
    final on = _anchors.contains(null) ? const <Anchor>[] : _anchors.cast<Anchor>();
    createDimension(at, on, drive, (id) {
      doc.setString(id, 'kind', aligned ? 'aligned' : 'linear');
      doc.setPoints(id, 'points', [PointW(a.x, a.y), PointW(b.x, b.y), PointW(at.x, at.y)]);
      if (!aligned) doc.setNumber(id, 'rotation', rot * 180 / math.pi);
    });
  }

  @override
  List<Preview> preview(Point2 cursor) {
    _nearestEnd(cursor);
    final a = _p0, b = _p1;
    if (a == null) return const [];
    if (b == null) return [PreviewLine(a, cursor)];
    final u = _polar(_rotation(cursor));
    final n = _perp(u);
    final d0 = a + n * _dot(cursor - a, n), d1 = b + n * _dot(cursor - b, n);
    final value = _dot(b - a, u).abs();
    return [
      PreviewLine(a, d0),
      PreviewLine(b, d1),
      PreviewLine(d0, d1),
      PreviewLabel((d0 + d1) * 0.5, formatLength(value, host.session.units)),
    ];
  }
}

/// Angular dimensions: two lines (the angle between them, on the side of the arc's location),
/// or Enter, then a vertex and a point on each leg.
class AngularDimTool extends DimTool {
  AngularDimTool(super.host, {super.driving});

  /// The driving angle between two lines that cross at [vertex], placed next. Its legs run
  /// toward the far ends of the lines.
  AngularDimTool.between(super.host, LineAnchor first, LineAnchor second, Point2 vertex) : super(driving: true) {
    Point2 far(LineAnchor k) => _len(k.a - vertex) > _len(k.b - vertex) ? k.a : k.b;
    _vertex = vertex;
    _leg1 = far(first);
    _leg2 = far(second);
    _anchors = [first.anchor, second.anchor];
  }

  bool _byPoints = false;
  Point2? _vertex, _leg1, _leg2;
  ({LineAnchor line, Point2 pick})? _first;
  List<Anchor> _anchors = const [];

  @override
  DraftToolKind get kind => driving ? DraftToolKind.driveAngular : DraftToolKind.dimAngular;
  @override
  String get name => l.toolDimAngular;
  @override
  String get prompt => _leg2 != null
      ? l.promptAngularArc
      : _byPoints
      ? (_vertex == null ? l.promptAngularVertex : (_leg1 == null ? l.promptAngularLeg1 : l.promptAngularLeg2))
      : (_first == null ? l.promptAngularFirst : l.promptAngularSecond);
  @override
  Point2? get lastPoint => _leg2 == null ? (_leg1 ?? _vertex) : _vertex;
  @override
  bool get picksEntity => !_byPoints && _leg2 == null;

  @override
  void enter() {
    if (!driving && !_byPoints && _first == null) {
      _byPoints = true;
      return;
    }
    finish();
  }

  @override
  void pickEntity(int id, Point2 at) {
    final line = lineAnchorAt(doc, id, at);
    if (line == null) throw StateError(l.draftPickLine);
    final (anchor: _, :a, :b) = line;
    // The leg runs from the crossing toward where the line was picked.
    final d = b - a;
    final pick = a + d * (_dot(at - a, d) / _dot(d, d));
    final first = _first;
    if (first == null) {
      _first = (line: line, pick: pick);
      return;
    }
    final v = lineIntersection(first.line.a, first.line.b, a, b);
    if (v == null) throw StateError(l.draftParallel);
    if (_len(first.pick - v) < 1e-9 || _len(pick - v) < 1e-9) throw StateError(l.draftPickAwayFromVertex);
    _vertex = v;
    _leg1 = first.pick;
    _leg2 = pick;
    _anchors = [first.line.anchor, line.anchor];
  }

  @override
  void point(Point2 p) {
    if (_leg2 != null) return place(p, drive: driving);
    if (!_byPoints) return;
    if (_vertex == null) {
      _vertex = p;
    } else if (_leg1 == null) {
      if (p == _vertex) throw StateError(l.draftSamePoint);
      _leg1 = p;
    } else {
      if (p == _vertex) throw StateError(l.draftSamePoint);
      _leg2 = p;
    }
  }

  /// At the arc step, a number is the arc's radius, on the cursor's side.
  @override
  void value(double v, Point2 cursor) {
    if (_leg2 == null) return super.value(v, cursor);
    if (!(v > 0)) throw StateError(l.draftRadiusPositive);
    final c = _vertex!;
    place(c + _unit(cursor - c) * v, drive: driving);
  }

  ({double start, double sweep}) _sector(Point2 at) {
    final c = _vertex!;
    double ang(Point2 p) => math.atan2(p.y - c.y, p.x - c.x);
    double sweep(double a0, double a1) {
      var s = (a1 - a0) % (2 * math.pi);
      if (s <= 0) s += 2 * math.pi;
      return s;
    }

    final a1 = ang(_leg1!), a2 = ang(_leg2!), a3 = ang(at);
    final s = sweep(a1, a2);
    return sweep(a1, a3) <= s ? (start: a1, sweep: s) : (start: a2, sweep: sweep(a2, a1));
  }

  @override
  void place(Point2 at, {required bool drive}) {
    final c = _vertex!, p1 = _leg1!, p2 = _leg2!;
    if (_len(at - c) == 0) throw StateError(l.draftSamePoint);
    createDimension(at, _anchors, drive, (id) {
      doc.setString(id, 'kind', 'angular');
      doc.setPoints(id, 'points', [
        for (final p in [c, p1, p2, at]) PointW(p.x, p.y),
      ]);
    });
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final c = _vertex;
    if (c == null) return const [];
    if (_leg1 == null) return [PreviewLine(c, cursor)];
    if (_leg2 == null) return [PreviewLine(c, _leg1!), PreviewLine(c, cursor)];
    final r = _len(cursor - c);
    if (r == 0) return const [];
    final s = _sector(cursor);
    return [
      PreviewLine(c, _leg1!),
      PreviewLine(c, _leg2!),
      PreviewArc(c, r, s.start, s.sweep),
      PreviewLabel(c + _polar(s.start + s.sweep / 2, r), _deg(s.sweep)),
    ];
  }
}

/// Radius and diameter dimensions: pick a circle or arc, then where the text goes.
class RadialDimTool extends DimTool {
  RadialDimTool(super.host, {required this.diameter, super.driving});

  /// The driving radius or diameter of [circle], placed next.
  RadialDimTool.of(super.host, CircleAnchor circle, {required this.diameter}) : super(driving: true) {
    _on(circle);
  }

  final bool diameter;
  Point2? _centre;
  double _r = 0;
  Anchor? _anchor;

  void _on(CircleAnchor c) {
    _centre = c.centre;
    _r = c.radius;
    _anchor = c.anchor;
  }

  @override
  DraftToolKind get kind => diameter
      ? (driving ? DraftToolKind.driveDiameter : DraftToolKind.dimDiameter)
      : (driving ? DraftToolKind.driveRadius : DraftToolKind.dimRadius);
  @override
  String get name => diameter ? l.toolDimDiameter : l.toolDimRadius;
  @override
  String get prompt => _centre == null ? l.promptDimCircle : l.promptDimLocation;
  @override
  Point2? get lastPoint => _centre;
  @override
  bool get picksEntity => _centre == null;

  @override
  void pickEntity(int id, Point2 at) {
    final circle = circleAnchorAt(doc, id, at);
    if (circle == null) throw StateError(l.draftPickCircle);
    _on(circle);
  }

  @override
  void point(Point2 p) {
    if (_centre != null) place(p, drive: driving);
  }

  @override
  void place(Point2 at, {required bool drive}) {
    final c = _centre!;
    var dir = _unit(at - c);
    if (dir == const Point2(0, 0)) dir = const Point2(1, 0);
    final pts = diameter ? [c - dir * _r, c + dir * _r, at] : [c, c + dir * _r, at];
    createDimension(at, [_anchor!], drive, (id) {
      doc.setString(id, 'kind', diameter ? 'diameter' : 'radial');
      doc.setPoints(id, 'points', [for (final q in pts) PointW(q.x, q.y)]);
    });
  }

  @override
  void value(double v, Point2 cursor) => throw StateError(l.draftNeedPoint);

  @override
  List<Preview> preview(Point2 cursor) {
    final c = _centre;
    if (c == null) return const [];
    var dir = _unit(cursor - c);
    if (dir == const Point2(0, 0)) dir = const Point2(1, 0);
    final text = '${diameter ? 'Ø' : 'R'}${formatLength(diameter ? 2 * _r : _r, host.session.units)}';
    return [
      PreviewLine(diameter ? c - dir * _r : c, _len(cursor - c) > _r ? cursor : c + dir * _r),
      PreviewLabel(cursor, text),
    ];
  }
}

enum MeasureMode { distance, angle, area }

/// Measure: distance (two points), angle (vertex and two points) or area and perimeter (points
/// until Enter, or a closed object). Results stay on the command bar; it repeats until Esc.
class MeasureTool extends DraftTool {
  MeasureTool(super.host);

  MeasureMode mode = MeasureMode.distance;
  final _points = <Point2>[];
  bool _object = false;

  /// The last measurement, for the command bar.
  String? result;

  String get _units => host.session.units;
  String _length(double mm) {
    final s = unitSuffix(_units);
    return s.isEmpty ? formatLength(mm, _units) : '${formatLength(mm, _units)} $s';
  }

  @override
  DraftToolKind get kind => DraftToolKind.measure;
  @override
  String get name => l.toolMeasure;
  @override
  String? get info => result;
  @override
  String get prompt => switch (mode) {
    MeasureMode.distance => _points.isEmpty ? l.promptFirstPoint : l.promptSecondPoint,
    MeasureMode.angle =>
      _points.isEmpty ? l.promptAngularVertex : (_points.length == 1 ? l.promptAngularLeg1 : l.promptAngularLeg2),
    MeasureMode.area => _object ? l.promptMeasureObject : (_points.isEmpty ? l.promptFirstPoint : l.promptMeasureArea),
  };
  @override
  List<ToolOption> get options => [
    if (mode != MeasureMode.distance) ToolOption('Distance', l.optionDistance),
    if (mode != MeasureMode.angle) ToolOption('Angle', l.optionAngle),
    if (mode != MeasureMode.area) ToolOption('ARea', l.optionArea, short: 'ar'),
    if (mode == MeasureMode.area && _points.isEmpty && !_object) ToolOption('Object', l.optionObject),
  ];
  @override
  Point2? get lastPoint => mode == MeasureMode.angle && _points.length == 2 ? _points.first : _points.lastOrNull;
  @override
  bool get picksEntity => _object;

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      _points.clear();
      _object = false;
      switch (o.keyword) {
        case 'Distance':
          mode = MeasureMode.distance;
        case 'Angle':
          mode = MeasureMode.angle;
        case 'ARea':
          mode = MeasureMode.area;
        case 'Object':
          _object = true;
      }
      return true;
    }
    return false;
  }

  @override
  void point(Point2 p) {
    if (_object) return;
    _points.add(p);
    switch (mode) {
      case MeasureMode.distance when _points.length == 2:
        final d = _points[1] - _points[0];
        result = l.measureDistance(
          _length(_len(d)),
          formatLength(d.x, _units),
          formatLength(d.y, _units),
          formatDegrees(_normDeg(math.atan2(d.y, d.x) * 180 / math.pi)),
        );
        _points.clear();
      case MeasureMode.angle when _points.length == 3:
        final c = _points[0];
        final a = _points[1] - c, b = _points[2] - c;
        if (_len(a) == 0 || _len(b) == 0) {
          _points.clear();
          throw StateError(l.draftSamePoint);
        }
        final ang = math.atan2(_cross(a, b).abs(), _dot(a, b));
        result = l.measureAngle(_deg(ang));
        _points.clear();
      default:
        break;
    }
  }

  @override
  void enter() {
    if (mode == MeasureMode.area && _points.length >= 3) {
      final m = outlineMeasure([for (final p in _points) PointW(p.x, p.y)]);
      result = l.measureArea(formatArea(m.area, _units), _length(m.perimeter));
      _points.clear();
      return;
    }
    if (_points.isEmpty && !_object) finish();
    _points.clear();
  }

  @override
  void pickEntity(int id, Point2 at) {
    final t = doc.entityType(id);
    ({double area, double perimeter})? m;
    if (t == 'circle') {
      final r = doc.getNumber(id, 'radius');
      m = (area: math.pi * r * r, perimeter: 2 * math.pi * r);
    } else if (t == 'polyline' && doc.getBool(id, 'closed')) {
      m = outlineMeasure(doc.getPoints(id, 'vertices'));
    } else if (t == 'ellipse' &&
        (doc.getNumber(id, 'end_param') - doc.getNumber(id, 'start_param')).abs() >= 2 * math.pi - 1e-9) {
      final major = doc.getPoint(id, 'major');
      final a = _len(major), b = a * doc.getNumber(id, 'ratio');
      // Ramanujan's approximation, within 1e-9 relative for these ratios.
      final h = (a - b) * (a - b) / ((a + b) * (a + b));
      m = (area: math.pi * a * b, perimeter: math.pi * (a + b) * (1 + 3 * h / (10 + math.sqrt(4 - 3 * h))));
    }
    if (m == null) throw StateError(l.draftPickClosed);
    result = l.measureArea(formatArea(m.area, _units), _length(m.perimeter));
    _object = false;
  }

  static double _normDeg(double d) => d < 0 ? d + 360 : d;

  @override
  List<Preview> preview(Point2 cursor) {
    if (_points.isEmpty) return const [];
    switch (mode) {
      case MeasureMode.distance:
        final a = _points.first;
        return [PreviewLine(a, cursor), PreviewLabel((a + cursor) * 0.5, _length(_len(cursor - a)))];
      case MeasureMode.angle:
        final c = _points.first;
        return [
          for (final p in [..._points.skip(1), cursor]) PreviewLine(c, p),
        ];
      case MeasureMode.area:
        final pts = [..._points, cursor];
        return [
          PreviewPolyline(pts, closed: true),
          if (pts.length >= 3)
            PreviewLabel(
              pts.reduce((a, b) => a + b) * (1 / pts.length),
              formatArea(outlineMeasure([for (final p in pts) PointW(p.x, p.y)]).area, _units),
            ),
        ];
    }
  }
}
