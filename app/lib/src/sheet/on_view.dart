// SPDX-License-Identifier: GPL-3.0-or-later
// What tools on a sheet point at (M6, ADR-022): a corner, edge or hole of a part, a line or circle of
// a drawing that a view shows, or something drawn on the paper itself. What is put on a view is kept
// in the view's own coordinates, so it has true sizes and goes where the view goes.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../draft/tools.dart';

/// Points as arrows.
extension Vec on Point2 {
  double dot(Point2 o) => x * o.x + y * o.y;
  double cross(Point2 o) => x * o.y - y * o.x;
  double get length => math.sqrt(x * x + y * y);
  Point2 get unit => length == 0 ? Point2.zero : this * (1 / length);
  Point2 get perp => Point2(-y, x);
  Point2 operator -() => Point2(-x, -y);
}

/// A view, as something to put things on.
final class ViewFrame {
  const ViewFrame._(this.id, this.position, this.target, this.scale, {required this.ofPart, required this.slanted});

  factory ViewFrame.of(AiocadDocument doc, int id) {
    final a = doc.getNumbers(id, 'axes');
    final z = [a[1] * a[5] - a[2] * a[4], a[2] * a[3] - a[0] * a[5], a[0] * a[4] - a[1] * a[3]];
    final ofPart = doc.getString(id, 'kind') != 'model';
    return ViewFrame._(
      id,
      doc.getPoint(id, 'position'),
      doc.getPoint(id, 'target'),
      doc.getNumber(id, 'scale'),
      ofPart: ofPart,
      slanted: ofPart && z.every((v) => v.abs() > 1e-6),
    );
  }

  final int id;
  final Point2 position, target;
  final double scale;

  /// Of the part; otherwise of the drawing or plan.
  final bool ofPart;

  /// The part is seen from a corner: lengths along its edges look shorter than they are.
  final bool slanted;

  Point2 toSheet(Point2 p) => position + (p - target) * (1 / scale);
  Point2 toView(Point2 p) => target + (p - position) * scale;
}

/// Something pointed at on a sheet, where it is on the paper.
final class Held {
  const Held(this.view, this.kind, this.a, {this.b = Point2.zero, this.radius = 0, this.shape, this.anchor});

  /// Null: on the paper itself, or in the drawing.
  final ViewFrame? view;

  /// Null: in a view of a part, but on nothing that can be measured.
  final SheetShapeKind? kind;

  /// The point, a circle's centre, or a line's ends.
  final Point2 a, b;

  /// Of a circle; of a line that is the axis of a round face, that face's.
  final double radius;

  /// What it is, for something to follow it.
  final ShapeRef? shape;
  final Anchor? anchor;

  bool get isLine => kind == SheetShapeKind.line;
  bool get isCircle => kind == SheetShapeKind.circle;

  bool same(Held o) => (shape != null && shape == o.shape) || (anchor != null && anchor == o.anchor);

  /// Shows what a click would take.
  List<Preview> get preview => [
    if (shape != null || (anchor != null && kind != SheetShapeKind.point))
      if (isCircle)
        PreviewCircle(a, radius)
      else if (isLine && radius == 0)
        PreviewLine(a, b, strong: true)
      else if (isLine) ...[
        PreviewLine(a, b),
        for (final side in [radius, -radius])
          PreviewLine(a + (b - a).unit.perp * side, b + (b - a).unit.perp * side, strong: true),
      ] else
        PreviewMark(a),
  ];
}

/// What is at [p] for a tool, within its reach: [snap] is what the pointer snapped to there.
/// Points only, unless [curves]. [reach]: how much of its reach is used, in a view of a part.
Held heldAt(DraftTool tool, Point2 p, Snap? snap, {bool curves = true, double reach = 1}) {
  final doc = tool.doc, vp = tool.host.viewport;
  Held drawn(ViewFrame? view, int owner) {
    Point2 there(Point2 q) => view?.toView(q) ?? q;
    Point2 paper(Point2 q) => view?.toSheet(q) ?? q;
    bool belongs(int id) => id != 0 && doc.exists(id) && _ownerOf(doc, id) == owner;
    if (snap != null && belongs(snap.id)) {
      final anchor = anchorOf(doc, Snap(there(snap.point), snap.kind, snap.id));
      if (anchor != null) return Held(view, SheetShapeKind.point, snap.point, anchor: anchor);
    }
    if (curves) {
      final id = vp.snap(p, aperture: tool.reach / tool.host.pixelSize, kinds: const {SnapKind.nearest}).id;
      if (belongs(id)) {
        final at = there(p);
        if (lineAnchorAt(doc, id, at) case final l?) {
          return Held(view, SheetShapeKind.line, paper(l.a), b: paper(l.b), anchor: l.anchor);
        }
        if (circleAnchorAt(doc, id, at) case final c?) {
          return Held(
            view,
            SheetShapeKind.circle,
            paper(c.centre),
            radius: c.radius / (view?.scale ?? 1),
            anchor: c.anchor,
          );
        }
      }
    }
    return Held(view, SheetShapeKind.point, p);
  }

  final sheet = tool.host.session.sheet;
  if (sheet == 0) return drawn(null, tool.host.session.space);
  if (snap != null && snap.id != 0 && doc.exists(snap.id) && _ownerOf(doc, snap.id) == sheet) {
    if (doc.entityType(snap.id) != 'view') return drawn(null, sheet);
  }
  if (vp.sheetShapeAt(p, tool.reach * reach) case final s?) {
    final view = ViewFrame.of(doc, s.view);
    return switch (s.kind) {
      null => Held(view, null, p),
      SheetShapeKind.point => Held(view, s.kind, view.toSheet(s.a), shape: s.ref),
      SheetShapeKind.line || SheetShapeKind.circle => Held(
        view,
        s.kind,
        view.toSheet(s.a),
        b: s.kind == SheetShapeKind.line ? view.toSheet(s.b) : Point2.zero,
        radius: s.radius / view.scale,
        shape: s.ref,
      ),
    };
  }
  final id = vp.viewAt(p);
  if (id == 0) return drawn(null, sheet);
  final view = ViewFrame.of(doc, id);
  return view.ofPart ? Held(view, null, p) : drawn(view, 0);
}

int _ownerOf(AiocadDocument doc, int id) {
  try {
    return doc.getRef(id, 'owner').id;
  } on AiocadCoreException {
    return 0; // a type that is never on or in anything
  }
}

/// Puts [points] of the paper into entity [id], on [view], following [on] if all of it can be
/// followed. Inside a transaction.
void putOn(AiocadDocument doc, int id, ViewFrame? view, List<Point2> points, List<Held> on) {
  doc
    ..setRef(id, 'view', EntityRef(view?.id ?? 0))
    ..setPoints(id, 'points', [
      for (final p in points.map((p) => view?.toView(p) ?? p)) PointW(p.x, p.y),
    ])
    ..setShapes(id, 'shapes', on.every((h) => h.shape != null) ? [for (final h in on) h.shape!] : const []);
}
