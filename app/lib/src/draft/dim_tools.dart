// SPDX-License-Identifier: GPL-3.0-or-later
// Attaching dimensions to objects and driving them (ADR-020): what a snapped point or a picked
// object is an anchor of, the step that takes a dimension's size, and the dimensions that fit a
// selection.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../model/units.dart';
import 'tools.dart';

/// The point of an object that [snap] landed on, or null: a grid point, a point typed or placed
/// by tracking, a crossing, or an object that can't be attached to (a wall).
Anchor? anchorOf(AiocadDocument doc, Snap? snap) {
  if (snap == null || snap.id == 0) return null;
  if (!const {SnapKind.endpoint, SnapKind.midpoint, SnapKind.centre, SnapKind.node}.contains(snap.kind)) return null;
  try {
    final a = doc.nearestPart(snap.id, snap.point);
    final p = doc.anchorPoint(a) - snap.point;
    // A polyline segment's middle is a snap but not an anchor.
    return p.x.abs() + p.y.abs() < 1e-6 ? a : null;
  } on AiocadCoreException {
    return null;
  }
}

typedef LineAnchor = ({Anchor anchor, Point2 a, Point2 b});

/// The line, or straight polyline segment, of [id] nearest [at]; null if it isn't one.
LineAnchor? lineAnchorAt(AiocadDocument doc, int id, Point2 at) {
  switch (doc.entityType(id)) {
    case 'line':
      return (anchor: Anchor(id), a: doc.getPoint(id, 'start'), b: doc.getPoint(id, 'end'));
    case 'polyline':
      final (anchor, a, b) = _segment(doc, id, at);
      return a.w == 0 ? (anchor: anchor, a: Point2(a.x, a.y), b: Point2(b.x, b.y)) : null;
    case 'sketch':
      final axis = doc.nearestPart(id, at, curve: true);
      return (anchor: axis, a: Point2.zero, b: axis.part == 'xaxis' ? const Point2(1, 0) : const Point2(0, 1));
    default:
      return null;
  }
}

typedef CircleAnchor = ({Anchor anchor, Point2 centre, double radius});

/// The circle, arc, or polyline arc, of [id] nearest [at]; null if it isn't one.
CircleAnchor? circleAnchorAt(AiocadDocument doc, int id, Point2 at) {
  switch (doc.entityType(id)) {
    case 'circle' || 'arc':
      return (anchor: Anchor(id), centre: doc.getPoint(id, 'centre'), radius: doc.getNumber(id, 'radius'));
    case 'polyline':
      final (anchor, a, b) = _segment(doc, id, at);
      if (a.w == 0) return null;
      // The centre is on the chord's normal; a bulge is the tangent of a quarter of the sweep.
      final dx = b.x - a.x, dy = b.y - a.y, h = (1 - a.w * a.w) / (4 * a.w);
      final chord = math.sqrt(dx * dx + dy * dy);
      return (
        anchor: anchor,
        centre: Point2((a.x + b.x) / 2 - dy * h, (a.y + b.y) / 2 + dx * h),
        radius: chord * (1 + a.w * a.w) / (4 * a.w.abs()),
      );
    default:
      return null;
  }
}

(Anchor, PointW, PointW) _segment(AiocadDocument doc, int id, Point2 at) {
  final anchor = doc.nearestPart(id, at, curve: true);
  final v = doc.getPoints(id, 'vertices');
  final i = int.parse(anchor.part.substring(1));
  return (anchor, v[i], v[(i + 1) % v.length]);
}

/// The point of [line], or of its extension, nearest [p].
Point2 footOn(Point2 p, LineAnchor line) {
  final d = line.b - line.a, v = p - line.a;
  return line.a + d * ((v.x * d.x + v.y * d.y) / (d.x * d.x + d.y * d.y));
}

/// The property that holds a dimension's size when it drives.
String sizeProperty(AiocadDocument doc, int id) => doc.getString(id, 'kind') == 'angular' ? 'angle' : 'length';

/// Makes a dimension drive what it measures, at its present size, or only measure it. Inside a
/// transaction.
void setDriving(AiocadDocument doc, int id, bool on) {
  final prop = sizeProperty(doc, id);
  if (on) {
    doc.setNumber(id, prop, doc.dimensionText(id).value);
  } else {
    doc.setExpression(id, prop, '');
  }
  doc.setBool(id, 'driving', on);
}

/// Dimension tools. Between points or objects that can be anchored, the dimension follows them.
/// A [driving] one also keeps its size, and the drawing with it.
abstract class DimTool extends DraftTool {
  DimTool(super.host, {this.driving = false});

  final bool driving;

  /// Where a driving dimension was refused because the drawing keeps that size already.
  Point2? _refused;

  @override
  List<ToolOption> get options => [if (_refused != null) ToolOption('Reference', l.optionReference)];

  @override
  bool option(String text) {
    final at = _refused;
    if (at == null || !options.last.matches(text)) return false;
    place(at, drive: false);
    return true;
  }

  /// Creates the dimension with its line, arc or text at [at].
  void place(Point2 at, {required bool drive});

  /// Creates the dimension on [anchors] (none: it stays where it is), then asks for its size.
  void createDimension(Point2 at, List<Anchor> anchors, bool drive, void Function(int id) set) {
    if (drive && anchors.isEmpty) throw StateError(l.dimNeedsObjects);
    try {
      final id = host.session.edit(name, strict: drive, () {
        final id = newEntity('dimension');
        set(id);
        doc.setAnchors(id, 'anchors', anchors);
        if (drive) setDriving(doc, id, true);
        return id;
      });
      if (anchors.isNotEmpty && canDrive(doc, id)) next = DimSizeTool(host, id, focus: driving && drive);
      finish();
    } on AiocadCoreException catch (e) {
      if (drive && e.refusedAsRedundant) _refused = at;
      rethrow;
    }
  }
}

/// Whether a dimension is on objects, in a direction that can drive them.
bool canDrive(AiocadDocument doc, int id) =>
    !_onSheet(doc, id) &&
    doc.getAnchors(id, 'anchors').isNotEmpty &&
    (doc.getString(id, 'kind') != 'linear' || doc.getNumber(id, 'rotation') % 90 == 0);

bool _onSheet(AiocadDocument doc, int id) {
  final owner = doc.getRef(id, 'owner').id;
  return owner != 0 && doc.entityType(owner) == 'sheet';
}

/// The size of a dimension, in the number field with its present value: a number or an expression
/// makes the drawing follow. Enter leaves it as it is, and so does going on with something else.
class DimSizeTool extends DraftTool {
  DimSizeTool(super.host, this.id, {this.focus = true});

  final int id;

  @override
  final bool focus;

  String get _prop => sizeProperty(doc, id);
  ExprExpect get _expect => _prop == 'angle' ? ExprExpect.angle : ExprExpect.length;
  bool get _driving => doc.getBool(id, 'driving');

  @override
  DraftToolKind get kind => DraftToolKind.dimSize;
  @override
  String get name => l.toolDimSize;
  @override
  String get prompt => _driving ? l.promptDimSizeDriving : l.promptDimSizeReference;
  @override
  Point2? get lastPoint => null;
  @override
  bool get takesPoints => false;

  @override
  late final String initialText = () {
    final expr = doc.getExpression(id, _prop);
    if (_driving && expr.isNotEmpty) return expr;
    final v = _driving ? doc.getNumber(id, _prop) : doc.dimensionText(id).value;
    return _expect == ExprExpect.length ? formatLength(v, host.session.units) : formatNumber(v);
  }();

  @override
  List<ToolOption> get options => [
    _driving ? ToolOption('Reference', l.optionReference) : ToolOption('Drive', l.optionDrive),
  ];

  @override
  bool option(String text) {
    if (options.single.keyword != text) return false; // whole: a single letter may be a variable
    host.session.edit(l.opDimSize, strict: true, () => setDriving(doc, id, !_driving));
    finish();
    return true;
  }

  @override
  void text(String text) {
    if (text != initialText) {
      final set = host.session.numberSetter(id, _prop, text, _expect);
      host.session.edit(l.opDimSize, strict: true, () {
        set();
        doc.setBool(id, 'driving', true);
      });
    }
    finish();
  }

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => const [];
}

/// A driving dimension that fits a selection.
typedef DimensionOffer = ({String kind, DraftTool Function(ToolHost host) tool});

/// The driving dimensions that fit the objects [ids]: a length, radius, distance or angle.
List<DimensionOffer> dimensionOffers(AiocadDocument doc, List<int> ids) {
  if (ids.isEmpty || ids.length > 2) return const [];
  final lines = <LineAnchor>[];
  final rounds = <CircleAnchor>[];
  final points = <(Anchor, Point2)>[];
  for (final id in ids) {
    switch (doc.entityType(id)) {
      case 'line':
        lines.add(lineAnchorAt(doc, id, Point2.zero)!);
      case 'circle' || 'arc':
        final c = circleAnchorAt(doc, id, Point2.zero)!;
        rounds.add(c);
        points.add((Anchor(id, 'centre'), c.centre));
      case 'point':
        points.add((Anchor(id), doc.getPoint(id, 'position')));
      default:
        return const [];
    }
  }
  DimensionOffer distance(List<Anchor> anchors, Point2 a, Point2 b) => (
    kind: 'distance',
    tool: (h) => LinearDimTool.between(h, anchors, a, b),
  );
  bool apart(Point2 p, LineAnchor line) {
    final off = p - footOn(p, line);
    return off.x.abs() + off.y.abs() >= 1e-6;
  }

  if (ids.length == 1) {
    if (lines.isNotEmpty) {
      return [
        (kind: 'length', tool: (h) => LinearDimTool.between(h, [lines[0].anchor], lines[0].a, lines[0].b)),
      ];
    }
    if (rounds.isEmpty) return const [];
    return [
      (kind: 'radius', tool: (h) => RadialDimTool.of(h, rounds[0], diameter: false)),
      (kind: 'diameter', tool: (h) => RadialDimTool.of(h, rounds[0], diameter: true)),
    ];
  }
  if (lines.length == 2) {
    final v = lineIntersection(lines[0].a, lines[0].b, lines[1].a, lines[1].b);
    if (v != null) return [(kind: 'angle', tool: (h) => AngularDimTool.between(h, lines[0], lines[1], v))];
    return [
      if (apart(lines[0].a, lines[1]))
        (kind: 'distance', tool: (h) => LinearDimTool.betweenLines(h, lines[0], lines[1])),
    ];
  }
  if (lines.length == 1) {
    final (anchor, p) = points[0];
    return [if (apart(p, lines[0])) distance([anchor, lines[0].anchor], p, footOn(p, lines[0]))];
  }
  return points[0].$2 == points[1].$2 ? const [] : [distance([points[0].$1, points[1].$1], points[0].$2, points[1].$2)];
}
