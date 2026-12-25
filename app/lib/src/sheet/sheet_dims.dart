// SPDX-License-Identifier: GPL-3.0-or-later
// Dimensions on sheets (M6, ADR-022): on edges, corners and holes of a part, on what a view of the
// drawing shows, and on what is drawn on the paper. One tool for all kinds: click what to measure,
// then where the dimension goes.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../draft/tools.dart';
import '../model/units.dart';
import 'on_view.dart';

typedef _Shape = ({String kind, double rotation, List<Point2> points, String text});

class SheetDimTool extends DraftTool {
  SheetDimTool(super.host, this.kind) : replaces = null;

  /// Gives a dimension that lost its edge a new one; the same kind, with its style and text.
  SheetDimTool.again(super.host, int id)
    : replaces = id,
      kind = switch (host.session.document.getString(id, 'kind')) {
        'angular' => DraftToolKind.dimAngular,
        'radial' => DraftToolKind.dimRadius,
        'diameter' => DraftToolKind.dimDiameter,
        'ordinate' => DraftToolKind.dimOrdinate,
        'linear' => DraftToolKind.dimLinear,
        _ => DraftToolKind.dimAligned,
      };

  @override
  final DraftToolKind kind;
  final int? replaces;

  final _held = <Held>[];
  final _picks = <Point2>[]; // where a line was clicked: the side an angle is on
  double? _lock; // linear: 0 or 90 when locked by an option

  bool get _lengths => kind == DraftToolKind.dimLinear || kind == DraftToolKind.dimAligned;
  bool get _angle => kind == DraftToolKind.dimAngular;
  bool get _ordinate => kind == DraftToolKind.dimOrdinate;
  bool get _round => kind == DraftToolKind.dimRadius || kind == DraftToolKind.dimDiameter;

  /// Everything to measure is there; the next click places the dimension.
  bool get _ready => _held.length == (_round ? 1 : 2);

  /// One of these is enough for a length: an edge, or a hole across.
  bool get _enough => _ready || (_lengths && _held.length == 1 && _alone(_held.first));
  bool _alone(Held h) => h.isLine || (h.isCircle && h.shape != null);

  @override
  String get name => switch (kind) {
    DraftToolKind.dimAngular => l.toolDimAngular,
    DraftToolKind.dimRadius => l.toolDimRadius,
    DraftToolKind.dimDiameter => l.toolDimDiameter,
    DraftToolKind.dimOrdinate => l.toolDimOrdinate,
    DraftToolKind.dimLinear => l.toolDimLinear,
    _ => l.toolDimAligned,
  };

  @override
  String get prompt {
    if (_ready) return _ordinate ? l.promptOrdinateText : l.promptDimLocation;
    if (_round) return l.promptDimHole;
    if (_angle) return _held.isEmpty ? l.promptAngularFirst : l.promptAngularSecond;
    if (_ordinate) return _held.isEmpty ? l.promptOrdinateFrom : l.promptOrdinatePoint;
    if (_held.isEmpty) return l.promptDimEdge;
    return _enough ? l.promptDimEdgeOrPlace : l.promptDimEdgeSecond;
  }

  @override
  List<ToolOption> get options => [
    if (_lengths && kind == DraftToolKind.dimLinear && _ready && !_held.any((h) => h.isLine)) ...[
      ToolOption('Horizontal', l.optionHorizontal),
      ToolOption('Vertical', l.optionVertical),
    ],
  ];

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      _lock = o.keyword == 'Horizontal' ? 0 : 90;
      return true;
    }
    return false;
  }

  @override
  Point2? get lastPoint => _held.lastOrNull?.a;

  /// Straight on from a corner is for drawing, not for picking edges.
  @override
  bool get tracks => _ready;

  @override
  void point(Point2 p) {
    if (_ready) return _place(p);
    final h = heldAt(this, p, snap, curves: !_ordinate);
    final first = _held.firstOrNull;
    if (first != null && _enough) {
      final another = h.shape != null || h.anchor != null;
      if (!another || h.view?.id != first.view?.id || h.same(first)) return _place(p);
    }
    _take(h, p);
  }

  void _take(Held h, Point2 at) {
    final first = _held.firstOrNull;
    if (h.kind == null) throw StateError(l.dimPickEdge);
    if (first != null && h.view?.id != first.view?.id) throw StateError(l.dimSameView);
    if ((h.view?.slanted ?? false) && !_round) throw StateError(l.dimSlanted);
    if (_round && !h.isCircle) throw StateError(l.dimPickHole);
    if (_angle) {
      if (!h.isLine) throw StateError(l.draftPickLine);
      if (first != null) {
        final v = lineIntersection(first.a, first.b, h.a, h.b);
        if (v == null) throw StateError(l.draftParallel);
        if ((_on(first, _picks.first) - v).length < 1e-9 || (_on(h, at) - v).length < 1e-9) {
          throw StateError(l.draftPickAwayFromVertex);
        }
      }
    }
    if (_ordinate) {
      if (h.isLine) throw StateError(l.dimPickPoint);
      if (first != null && h.a == first.a) throw StateError(l.draftSamePoint);
    }
    if (_lengths && first != null) {
      if (first.isLine && h.isLine) {
        final u = (first.b - first.a).unit;
        if (u.cross((h.b - h.a).unit).abs() > 1e-6) throw StateError(l.dimNotParallel);
      }
      final [a, b] = _between(first, h, at);
      if ((a - b).length < 1e-9) throw StateError(l.draftSamePoint);
    }
    _held.add(h);
    _picks.add(at);
  }

  static Point2 _on(Held line, Point2 p) {
    final d = line.b - line.a;
    return line.a + d * ((p - line.a).dot(d) / d.dot(d));
  }

  /// The ends of a length between two things, for a dimension line at [at]. Between lines, from the
  /// end nearer to it.
  static List<Point2> _between(Held p, Held q, Point2 at) {
    if (!p.isLine && !q.isLine) return [p.a, q.a];
    if (!q.isLine) return [_on(p, q.a), q.a];
    if (!p.isLine) return [p.a, _on(q, p.a)];
    final u = (p.b - p.a).unit;
    final a = (p.a - at).dot(u).abs() <= (p.b - at).dot(u).abs() ? p.a : p.b;
    return [a, _on(q, a)];
  }

  _Shape _shape(Point2 at) {
    final first = _held.first;
    if (_round) {
      var dir = (at - first.a).unit;
      if (dir == Point2.zero) dir = const Point2(1, 0);
      final rim = first.a + dir * first.radius;
      return kind == DraftToolKind.dimDiameter
          ? (kind: 'diameter', rotation: 0, points: [first.a - dir * first.radius, rim, at], text: '')
          : (kind: 'radial', rotation: 0, points: [first.a, rim, at], text: '');
    }
    if (_angle) {
      final [p, q] = _held;
      final v = lineIntersection(p.a, p.b, q.a, q.b)!;
      return (kind: 'angular', rotation: 0, points: [v, _on(p, _picks[0]), _on(q, _picks[1]), at], text: '');
    }
    if (_ordinate) {
      // The way the text goes from the point tells which of its two places it is.
      final way = at - _held[1].a;
      return (
        kind: 'ordinate',
        rotation: way.y.abs() >= way.x.abs() ? 0 : 90,
        points: [first.a, _held[1].a, at],
        text: '',
      );
    }
    final aligned = kind == DraftToolKind.dimAligned;
    if (_held.length == 1 && first.isCircle) {
      final rotation = _rotation(first.a - Point2(first.radius, first.radius), first.a + Point2(first.radius, first.radius), at);
      final u = rotation == 0 ? const Point2(1, 0) : const Point2(0, 1);
      return (
        kind: 'linear',
        rotation: rotation,
        points: [first.a - u * first.radius, first.a + u * first.radius, at],
        text: 'Ø<>',
      );
    }
    if (_held.length == 1 && first.radius > 0) {
      final u = (first.b - first.a).unit, n = u.perp * first.radius;
      final end = (first.a - at).dot(u).abs() <= (first.b - at).dot(u).abs() ? first.a : first.b;
      return (kind: 'aligned', rotation: 0, points: [end - n, end + n, at], text: 'Ø<>');
    }
    final [a, b] = _held.length == 1 ? [first.a, first.b] : _between(first, _held[1], at);
    // Across from a line there is only one way to measure.
    if (aligned || (_held.length == 2 && _held.any((h) => h.isLine))) {
      return (kind: 'aligned', rotation: 0, points: [a, b, at], text: '');
    }
    return (kind: 'linear', rotation: _lock ?? _rotation(a, b, at), points: [a, b, at], text: '');
  }

  /// Level when the dimension is above or below what it measures, upright beside it.
  static double _rotation(Point2 a, Point2 b, Point2 at) {
    double out(double v, double p, double q) => math.max(0, math.max(math.min(p, q) - v, v - math.max(p, q)));
    return out(at.y, a.y, b.y) >= out(at.x, a.x, b.x) ? 0 : 90;
  }

  /// What the dimension follows in a drawing: ends and centres as points, two lines as the end of
  /// one and the other. Empty if some of it can't be followed.
  List<Anchor> _anchors(_Shape s) {
    final view = _held.first.view;
    if ((view?.ofPart ?? false) || _held.any((h) => h.anchor == null)) return const [];
    Anchor? point(Held h, Point2 at) {
      if (h.kind == SheetShapeKind.point) return h.anchor;
      final p = view?.toView(at) ?? at;
      final a = doc.nearestPart(h.anchor!.id, p);
      return (doc.anchorPoint(a) - p).length < 1e-6 ? a : null;
    }

    final all = <Anchor?>[];
    if (_round || _angle || (_held.length == 1)) {
      all.addAll([for (final h in _held) h.anchor]);
    } else {
      final [p, q] = _held;
      if (p.isLine && !q.isLine) {
        all.addAll([point(q, s.points[1]), p.anchor]);
      } else {
        all.addAll([point(p, s.points[0]), q.isLine ? q.anchor : point(q, s.points[1])]);
      }
    }
    return all.contains(null) ? const [] : all.cast<Anchor>();
  }

  void _place(Point2 at) {
    if (_angle && (at - lineIntersection(_held[0].a, _held[0].b, _held[1].a, _held[1].b)!).length == 0) {
      throw StateError(l.draftSamePoint);
    }
    final s = _shape(at);
    final anchors = _anchors(s);
    host.session.edit(name, () {
      final id = replaces ?? newEntity('dimension');
      doc.setString(id, 'kind', s.kind);
      // First what goes, so that it never measures a part and a drawing at once.
      if (replaces != null) doc.setAnchors(id, 'anchors', const []);
      doc.setNumber(id, 'rotation', s.rotation);
      putOn(doc, id, _held.first.view, s.points, _held);
      if (anchors.isNotEmpty) doc.setAnchors(id, 'anchors', anchors);
      if (replaces == null || doc.getString(id, 'text') == 'Ø<>') doc.setString(id, 'text', s.text);
      if (replaces != null) doc.setBool(id, 'lost', false);
      return id;
    });
    if (_ordinate && replaces == null) {
      _held.removeLast(); // more from the same corner, until Enter
      _picks.removeLast();
    } else {
      finish();
    }
  }

  /// At the last step a number is how far the dimension line is from what it measures, on paper.
  @override
  void value(double v, Point2 cursor) {
    if (!_enough) throw StateError(l.dimPickEdge);
    if (_angle) {
      if (!(v > 0)) throw StateError(l.draftRadiusPositive);
      final c = lineIntersection(_held[0].a, _held[0].b, _held[1].a, _held[1].b)!;
      return _place(c + (cursor - c).unit * v);
    }
    if (!_lengths) throw StateError(l.draftNeedPoint);
    final s = _shape(cursor);
    final [a, b, _] = s.points;
    final r = s.rotation * math.pi / 180;
    final u = s.kind == 'linear' ? Point2(math.cos(r), math.sin(r)) : (b - a).unit, n = u.perp;
    final db = (b - a).dot(n), dc = (cursor - a).dot(n);
    final edge = dc >= db / 2 ? math.max(0.0, db) + v : math.min(0.0, db) - v;
    _place(a + n * edge + u * (cursor - a).dot(u));
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final h = _ready ? null : heldAt(this, cursor, snap, curves: !_ordinate);
    final under = h != null && !(_held.isNotEmpty && h.same(_held.first)) ? h.preview : const <Preview>[];
    if (!_enough || under.isNotEmpty) return [for (final k in _held) ...k.preview, ...under];
    final s = _shape(cursor), scale = _held.first.view?.scale ?? 1, p = s.points;
    String size(double onPaper) => formatLength(onPaper * scale, host.session.units);
    switch (s.kind) {
      case 'angular':
        final r = (cursor - p[0]).length;
        if (r == 0) return const [];
        double angle(Point2 q) => math.atan2(q.y - p[0].y, q.x - p[0].x);
        double turn(double from, double to) {
          final t = (to - from) % (2 * math.pi);
          return t <= 0 ? t + 2 * math.pi : t;
        }

        final a1 = angle(p[1]), a2 = angle(p[2]), whole = turn(a1, a2);
        final first = turn(a1, angle(cursor)) <= whole;
        final start = first ? a1 : a2, sweep = first ? whole : turn(a2, a1), mid = start + sweep / 2;
        return [
          PreviewLine(p[0], p[1]),
          PreviewLine(p[0], p[2]),
          PreviewArc(p[0], r, start, sweep),
          PreviewLabel(
            p[0] + Point2(math.cos(mid), math.sin(mid)) * r,
            '${formatNumber(sweep * 180 / math.pi)}°',
          ),
        ];
      case 'radial' || 'diameter':
        final beyond = (cursor - _held.first.a).length > _held.first.radius;
        final r = _held.first.radius;
        return [
          PreviewLine(p[0], beyond ? cursor : p[1]),
          PreviewLabel(cursor, s.kind == 'radial' ? 'R${size(r)}' : 'Ø${size(2 * r)}'),
        ];
      case 'ordinate':
        final d = p[1] - p[0];
        return [PreviewLine(p[1], cursor), PreviewLabel(cursor, size((s.rotation == 0 ? d.x : d.y).abs()))];
      default:
        final r = s.rotation * math.pi / 180;
        final u = s.kind == 'linear' ? Point2(math.cos(r), math.sin(r)) : (p[1] - p[0]).unit, n = u.perp;
        final d0 = p[0] + n * (cursor - p[0]).dot(n), d1 = p[1] + n * (cursor - p[1]).dot(n);
        return [
          PreviewLine(p[0], d0),
          PreviewLine(p[1], d1),
          PreviewLine(d0, d1),
          PreviewLabel((d0 + d1) * 0.5, '${s.text.isEmpty ? '' : 'Ø'}${size((p[1] - p[0]).dot(u).abs())}'),
        ];
    }
  }
}

/// Whether a dimension on a sheet measures something of a part, or did.
bool measuresPart(AiocadDocument doc, int id) {
  final view = doc.getRef(id, 'view').id;
  return view != 0 && doc.getString(view, 'kind') != 'model';
}
