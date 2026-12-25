// SPDX-License-Identifier: GPL-3.0-or-later
// Grips: the handles on selected entities. Dragging one stretches a point or moves the entity,
// in one transaction (M2 plan, "Draft UI part 2").
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../sheet/on_view.dart';
import 'tools.dart';

final class Grip {
  Grip(this.id, this.at, this.preview, this.apply, {this.part});

  /// The entity it belongs to.
  final int id;
  final Point2 at;

  /// What the engine calls this grip when it drags the entity with its constraints ([RuleDrag]);
  /// null for entities that can't have any.
  final String? part;

  /// The rubber band while dragged to `to`.
  final List<Preview> Function(Point2 to) preview;

  /// Applies the drag (inside the caller's transaction).
  final void Function(AiocadDocument doc, Point2 to) apply;
}

double _dist(Point2 a, Point2 b) => math.sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
double _rad(double deg) => deg * math.pi / 180;
double _deg(double rad) => rad * 180 / math.pi;
Point2 _polar(Point2 c, double r, double a) => Point2(c.x + r * math.cos(a), c.y + r * math.sin(a));

bool _onSheet(AiocadDocument doc, int id) {
  final owner = doc.getRef(id, 'owner').id;
  return owner != 0 && doc.entityType(owner) == 'sheet';
}

/// Moves the whole entity: its grip goes to `to`.
Grip _mover(int id, Point2 at, List<Preview> Function(Point2 delta) ghost, {String? part}) => Grip(
  id,
  at,
  (to) => [PreviewLine(at, to), ...ghost(to - at)],
  (doc, to) => doc.move([id], to - at),
  part: part,
);

/// Grips on the points of a dimension, leader or centre mark on a sheet. They are where it is
/// drawn, which may have followed a part since; what is attached keeps to that, so only the rest
/// has grips.
List<Grip> _noteGrips(AiocadDocument doc, int id, List<Point2> drawn) {
  final view = switch (doc.getRef(id, 'view').id) {
    0 => null,
    final v => ViewFrame.of(doc, v),
  };
  final type = doc.entityType(id);
  final pts = drawn.isNotEmpty
      ? drawn
      : [for (final p in doc.getPoints(id, 'points')) view?.toSheet(Point2(p.x, p.y)) ?? Point2(p.x, p.y)];
  final held =
      doc.getShapes(id, 'shapes').isNotEmpty || (type == 'dimension' && doc.getAnchors(id, 'anchors').isNotEmpty);
  final from = !held
      ? 0
      : switch (type) {
          'dimension' => pts.length - 1,
          'leader' => 1,
          _ => pts.length,
        };
  return [
    for (var i = from; i < pts.length; ++i)
      Grip(
        id,
        pts[i],
        (to) => type == 'leader'
            ? [PreviewPolyline([for (var k = 0; k < pts.length; ++k) k == i ? to : pts[k]])]
            : [PreviewLine(pts[i], to)],
        (d, to) => d.setPoints(id, 'points', [
          for (var k = 0; k < pts.length; ++k)
            if (view?.toView(k == i ? to : pts[k]) ?? (k == i ? to : pts[k]) case final p) PointW(p.x, p.y),
        ]),
      ),
  ];
}

/// The grips of entity `id`, or none for types without any. [drawn]: where the points of what is
/// on a sheet are now.
List<Grip> gripsOf(AiocadDocument doc, int id, {List<Point2> Function(int id)? drawn}) {
  switch (doc.entityType(id)) {
    case 'line':
      final a = doc.getPoint(id, 'start'), b = doc.getPoint(id, 'end');
      final mid = Point2((a.x + b.x) / 2, (a.y + b.y) / 2);
      return [
        Grip(id, a, (to) => [PreviewLine(to, b)], (d, to) => d.setPoint(id, 'start', to), part: 'start'),
        Grip(id, b, (to) => [PreviewLine(a, to)], (d, to) => d.setPoint(id, 'end', to), part: 'end'),
        _mover(id, mid, (v) => [PreviewLine(a + v, b + v)], part: 'mid'),
      ];
    case 'circle':
      final c = doc.getPoint(id, 'centre');
      final r = doc.getNumber(id, 'radius');
      return [
        _mover(id, c, (v) => [PreviewCircle(c + v, r)], part: 'centre'),
        for (var k = 0; k < 4; ++k)
          Grip(
            id,
            _polar(c, r, k * math.pi / 2),
            (to) => [PreviewCircle(c, _dist(c, to))],
            (d, to) => d.setNumber(id, 'radius', _dist(c, to)),
            part: 'radius',
          ),
      ];
    case 'arc':
      final c = doc.getPoint(id, 'centre');
      final r = doc.getNumber(id, 'radius');
      final s = _rad(doc.getNumber(id, 'start_angle')), e = _rad(doc.getNumber(id, 'end_angle'));
      var sweep = e - s;
      while (sweep <= 0) {
        sweep += 2 * math.pi;
      }
      double angleTo(Point2 p) => math.atan2(p.y - c.y, p.x - c.x);
      return [
        _mover(id, c, (v) => [PreviewArc(c + v, r, s, sweep)], part: 'centre'),
        Grip(id, _polar(c, r, s), (to) {
          var sw = e - angleTo(to);
          while (sw <= 0) {
            sw += 2 * math.pi;
          }
          return [PreviewArc(c, r, angleTo(to), sw)];
        }, (d, to) => d.setNumber(id, 'start_angle', _deg(angleTo(to))), part: 'start'),
        Grip(id, _polar(c, r, e), (to) {
          var sw = angleTo(to) - s;
          while (sw <= 0) {
            sw += 2 * math.pi;
          }
          return [PreviewArc(c, r, s, sw)];
        }, (d, to) => d.setNumber(id, 'end_angle', _deg(angleTo(to))), part: 'end'),
        Grip(
          id,
          _polar(c, r, s + sweep / 2),
          (to) => [PreviewArc(c, _dist(c, to), s, sweep)],
          (d, to) => d.setNumber(id, 'radius', _dist(c, to)),
          part: 'radius',
        ),
      ];
    case 'polyline':
      final v = doc.getPoints(id, 'vertices');
      final closed = doc.getBool(id, 'closed');
      return [
        for (var i = 0; i < v.length; ++i)
          Grip(
            id,
            Point2(v[i].x, v[i].y),
            (to) {
              final pts = [for (var k = 0; k < v.length; ++k) k == i ? to : Point2(v[k].x, v[k].y)];
              return [PreviewPolyline(pts, closed: closed)];
            },
            (d, to) => d.setPoints(id, 'vertices', [
              for (var k = 0; k < v.length; ++k) k == i ? PointW(to.x, to.y, v[k].w) : v[k],
            ]),
            part: 'v$i',
          ),
      ];
    case 'point':
      return [_mover(id, doc.getPoint(id, 'position'), (_) => const [], part: '')];
    case 'image':
      final v = pictureCorners(doc, id);
      final w = doc.getNumber(id, 'width'), h = doc.getNumber(id, 'height');
      final turn = _rad(doc.getNumber(id, 'rotation'));
      Preview outline(List<Point2> c) => PreviewPolyline(c, closed: true);
      List<Point2> laid(double k, double t) {
        final along = _polar(Point2.zero, w * k, t), up = _polar(Point2.zero, h * k, t + math.pi / 2);
        return [v[0], v[0] + along, v[0] + along + up, v[0] + up];
      }
      // The opposite corner scales it, the one along its bottom edge turns it: about the first.
      final diagonal = v[2] - v[0];
      double scaleTo(Point2 to) {
        final d = to - v[0];
        return math.max((d.x * diagonal.x + d.y * diagonal.y) / (w * w + h * h), 1e-3);
      }
      double turnTo(Point2 to) => math.atan2(to.y - v[0].y, to.x - v[0].x);
      return [
        _mover(id, v[0], (d) => [outline([for (final c in v) c + d])]),
        _mover(id, (v[0] + v[2]) * 0.5, (d) => [outline([for (final c in v) c + d])]),
        Grip(id, v[2], (to) => [outline(laid(scaleTo(to), turn))], (d, to) {
          final k = scaleTo(to);
          d
            ..setNumber(id, 'width', w * k)
            ..setNumber(id, 'height', h * k);
        }),
        Grip(
          id,
          v[1],
          (to) => [outline(laid(1, turnTo(to)))],
          (d, to) => d.setNumber(id, 'rotation', (_deg(turnTo(to)) + 360) % 360),
        ),
      ];
    case 'text':
    case 'insert':
      final p = doc.getPoint(id, 'position');
      return [_mover(id, p, (_) => const [])];
    case 'ellipse':
      final c = doc.getPoint(id, 'centre');
      return [_mover(id, c, (_) => const [], part: 'centre')];
    case 'leader' || 'centre_mark':
      return _noteGrips(doc, id, drawn?.call(id) ?? const []);
    case 'dimension' when _onSheet(doc, id):
      return _noteGrips(doc, id, drawn?.call(id) ?? const []);
    case 'table' || 'field':
      return [_mover(id, doc.getPoint(id, 'position'), (_) => const [])];
    case 'dimension':
      final pts = doc.getPoints(id, 'points');
      return [
        for (var i = 0; i < pts.length; ++i)
          Grip(
            id,
            Point2(pts[i].x, pts[i].y),
            (to) => [PreviewLine(Point2(pts[i].x, pts[i].y), to)],
            (d, to) => d.setPoints(id, 'points', [
              for (var k = 0; k < pts.length; ++k) k == i ? PointW(to.x, to.y, pts[k].w) : pts[k],
            ]),
          ),
      ];
    case 'view':
      return _viewGrips(doc, id);
    case 'wall':
      return _wallGrips(doc, id);
    case 'opening':
      final wall = doc.getRef(id, 'wall').id;
      if (!doc.exists(wall)) return const [];
      final w = WallInfo.of(doc, wall);
      final width = doc.getNumber(id, 'width');
      final at = w.at(doc.getNumber(id, 'offset'), w.middle);
      double along(Point2 to) =>
          w.length < width ? w.length / 2 : w.locate(to).along.clamp(width / 2, w.length - width / 2).toDouble();
      return [
        Grip(id, at, (to) {
          final c = along(to);
          return [PreviewLine(w.at(c - width / 2, w.middle), w.at(c + width / 2, w.middle))];
        }, (d, to) => d.setNumber(id, 'offset', along(to))),
      ];
    case 'column':
      final c = doc.getPoint(id, 'centre');
      return [_mover(id, c, (_) => const [])];
    case 'room':
      return [_mover(id, doc.getPoint(id, 'label'), (_) => const [])];
    case 'north_arrow':
      return [_mover(id, doc.getPoint(id, 'position'), (_) => const [])];
    case 'stair':
      final at = doc.getPoint(id, 'position');
      final info = doc.stairInfo(floor: doc.getRef(id, 'owner').id, id: id);
      final turn = _rad(doc.getNumber(id, 'rotation'));
      double way(Point2 to) => (_deg(math.atan2(to.y - at.y, to.x - at.x)) + 360) % 360;
      // Its start moves it, and a handle beyond its first step turns it.
      final far = _polar(at, math.max(doc.getNumber(id, 'going') * 2, doc.getNumber(id, 'width')), turn);
      List<Point2> moved(List<Point2> ring, Point2 Function(Point2) f) => [for (final p in ring) f(p)];
      return [
        _mover(id, at, (v) => [for (final r in info.steps) PreviewPolyline(moved(r, (p) => p + v), closed: true)]),
        Grip(id, far, (to) {
          final by = _rad(way(to)) - turn, c = math.cos(by), s = math.sin(by);
          Point2 spun(Point2 p) {
            final d = p - at;
            return Point2(at.x + d.x * c - d.y * s, at.y + d.x * s + d.y * c);
          }
          return [for (final r in info.steps) PreviewPolyline(moved(r, spun), closed: true)];
        }, (d, to) => d.setNumber(id, 'rotation', way(to))),
      ];
    case 'beam':
      final a = doc.getPoint(id, 'start'), b = doc.getPoint(id, 'end');
      return [
        Grip(id, a, (to) => [PreviewLine(to, b)], (d, to) => d.setPoint(id, 'start', to)),
        Grip(id, b, (to) => [PreviewLine(a, to)], (d, to) => d.setPoint(id, 'end', to)),
        _mover(id, (a + b) * 0.5, (v) => [PreviewLine(a + v, b + v)]),
      ];
    case 'plot' || 'slab' || 'roof':
      final v = doc.getPoints(id, 'vertices');
      return [
        for (var i = 0; i < v.length; ++i)
          Grip(
            id,
            Point2(v[i].x, v[i].y),
            (to) => [
              PreviewPolyline([for (var k = 0; k < v.length; ++k) k == i ? to : Point2(v[k].x, v[k].y)], closed: true),
            ],
            (d, to) => d.setPoints(id, 'vertices', [
              for (var k = 0; k < v.length; ++k) k == i ? PointW(to.x, to.y, v[k].w) : v[k],
            ]),
          ),
      ];
    default:
      return const [];
  }
}

/// A view's middle, and the corners of a view of the drawing: they show more or less of it, without
/// moving what is on the paper.
List<Grip> _viewGrips(AiocadDocument doc, int id) {
  final area = doc.viewArea(id);
  final mid = (area.min + area.max) * 0.5;
  return [
    _mover(id, mid, (v) => [viewOutline(area, v)]),
    if (doc.getString(id, 'kind') == 'model')
      for (final (corner, other) in [
        (area.min, area.max),
        (Point2(area.max.x, area.min.y), Point2(area.min.x, area.max.y)),
        (area.max, area.min),
        (Point2(area.min.x, area.max.y), Point2(area.max.x, area.min.y)),
      ])
        Grip(
          id,
          corner,
          (to) => [
            viewOutline((
              min: Point2(math.min(to.x, other.x), math.min(to.y, other.y)),
              max: Point2(math.max(to.x, other.x), math.max(to.y, other.y)),
            )),
          ],
          (d, to) {
            final at = d.getPoint(id, 'position'), target = d.getPoint(id, 'target');
            final centre = (to + other) * 0.5;
            d
              ..setPoint(id, 'position', centre)
              ..setPoint(id, 'target', target + (centre - at) * d.getNumber(id, 'scale'))
              ..setNumber(id, 'width', math.max((to.x - other.x).abs(), 1))
              ..setNumber(id, 'height', math.max((to.y - other.y).abs(), 1));
          },
        ),
  ];
}

/// A wall's ends and middle. An end's grip takes the other walls' ends at that corner along, so
/// the corner stays joined; the middle moves the wall with its openings.
List<Grip> _wallGrips(AiocadDocument doc, int id) {
  final w = WallInfo.of(doc, id);
  final mid = (w.a + w.b) * 0.5;
  Grip end(String prop, Point2 at, Point2 other) {
    final joined = endsAt(doc, doc.getRef(id, 'owner').id, at, except: id);
    final others = [for (final (j, p) in joined) (p == 'start' ? doc.getPoint(j, 'end') : doc.getPoint(j, 'start'))];
    return Grip(id, at, (to) => [PreviewLine(to, other), for (final o in others) PreviewLine(to, o)], (d, to) {
      d.setPoint(id, prop, to);
      for (final (j, p) in joined) {
        d.setPoint(j, p, to);
      }
    });
  }

  return [
    end('start', w.a, w.b),
    end('end', w.b, w.a),
    _mover(id, mid, (v) => [PreviewLine(w.a + v, w.b + v)]),
  ];
}
