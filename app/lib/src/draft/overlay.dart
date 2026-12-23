// SPDX-License-Identifier: GPL-3.0-or-later
// What Draft mode paints over the drawing: the tool's rubber band, the snap marker (AutoCAD's
// shapes), tracking lines and the cursor.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import 'draft_controller.dart';
import 'tools.dart';

class DraftOverlayPainter extends CustomPainter {
  DraftOverlayPainter({required this.draft, required this.view, required this.colour, required this.crosshair})
    : super(repaint: draft);

  final DraftController draft;
  final View2D view;
  final Color colour;

  /// Desktop: a small crosshair at the cursor. Touch: the marker alone.
  final bool crosshair;

  static const snapColour = Color(0xFF00B050);
  static const gripColour = Color(0xFF2F6FED);
  static const labelBackground = Color(0xE0202833);
  static const labelText = Color(0xFFFFFFFF);
  static const hotGripColour = Color(0xFFE0402A);
  static const windowColour = Color(0xFF2F6FED);
  static const crossingColour = Color(0xFF1F9D55);

  /// Window (left to right): solid blue. Crossing (right to left): dashed green.
  void _box(Canvas canvas, SelectionBox b) {
    final r = Rect.fromPoints(_s(b.from), _s(b.to));
    final colour = b.crossing ? crossingColour : windowColour;
    canvas.drawRect(r, Paint()..color = colour.withValues(alpha: 0.12));
    final edge = Paint()
      ..color = colour
      ..strokeWidth = 1;
    if (!b.crossing) {
      canvas.drawRect(r, edge..style = PaintingStyle.stroke);
      return;
    }
    void dashed(Offset a, Offset c) {
      final d = c - a;
      final len = d.distance;
      if (len == 0) return;
      final u = d / len;
      for (var t = 0.0; t < len; t += 8) {
        canvas.drawLine(a + u * t, a + u * math.min(t + 4, len), edge);
      }
    }

    dashed(r.topLeft, r.topRight);
    dashed(r.topRight, r.bottomRight);
    dashed(r.bottomRight, r.bottomLeft);
    dashed(r.bottomLeft, r.topLeft);
  }

  static const trackColour = Color(0xFF2F80ED);

  Offset _s(Point2 p) => view.worldToScreen(p);

  @override
  void paint(Canvas canvas, Size size) {
    final tool = draft.tool;
    final at = draft.effective;
    final band = Paint()
      ..color = colour.withValues(alpha: 0.85)
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1.2;
    if (tool != null) {
      for (final p in tool.preview(at)) {
        _preview(canvas, p, band);
      }
      final from = tool.lastPoint;
      if (from != null && draft.snap == null && (draft.ortho || draft.polar) && at != draft.cursor) {
        _trackLine(canvas, size, from, at);
      }
    }
    final hot = draft.hotGrip;
    if (hot != null) {
      if (draft.ruleDrag == null) {
        for (final p in hot.preview(at)) {
          _preview(canvas, p, band);
        }
      }
    }
    // What constraints move, as solved; also for the moment between release and the edit.
    for (final line in draft.ruleDrag?.outline ?? const <List<Point2>>[]) {
      _preview(canvas, PreviewPolyline(line), band);
    }
    final b = draft.box;
    if (b != null) _box(canvas, b);
    for (final g in draft.grips) {
      final c = _s(g.at);
      final r = Rect.fromCenter(center: c, width: 9, height: 9);
      canvas.drawRect(r, Paint()..color = identical(g, hot) ? hotGripColour : gripColour);
      canvas.drawRect(
        r,
        Paint()
          ..color = const Color(0xFFFFFFFF)
          ..style = PaintingStyle.stroke
          ..strokeWidth = 1,
      );
    }
    final snap = draft.snap;
    if (snap?.kind != null) _marker(canvas, _s(snap!.point), snap.kind!);
    if (crosshair) {
      final c = _s(at);
      final cross = Paint()
        ..color = colour
        ..strokeWidth = 1;
      const r = 14.0;
      canvas.drawLine(c.translate(-r, 0), c.translate(r, 0), cross);
      canvas.drawLine(c.translate(0, -r), c.translate(0, r), cross);
      canvas.drawRect(Rect.fromCenter(center: c, width: 6, height: 6), cross..style = PaintingStyle.stroke);
    }
  }

  void _preview(Canvas canvas, Preview p, Paint paint) {
    switch (p) {
      case PreviewLine(:final a, :final b, :final strong):
        canvas.drawLine(
          _s(a),
          _s(b),
          strong
              ? (Paint()
                  ..color = snapColour
                  ..strokeWidth = 3)
              : paint,
        );
      case PreviewMark(:final at):
        canvas.drawCircle(_s(at), 5, Paint()..color = snapColour);
      case PreviewCircle(:final centre, :final radius):
        canvas.drawCircle(_s(centre), radius / view.mmPerLogicalPixel, paint);
      case PreviewArc(:final centre, :final radius, :final start, :final sweep):
        final c = _s(centre);
        final r = radius / view.mmPerLogicalPixel;
        // Screen y points down: angles flip sign.
        canvas.drawArc(Rect.fromCircle(center: c, radius: r), -start, -sweep, false, paint);
      case PreviewLabel(:final at, :final text):
        final tp = TextPainter(
          text: TextSpan(
            text: text,
            style: TextStyle(color: labelText, fontSize: 12, fontFeatures: const [FontFeature.tabularFigures()]),
          ),
          textDirection: TextDirection.ltr,
        )..layout();
        final o = _s(at) + const Offset(10, -24);
        final r = RRect.fromRectAndRadius(
          Rect.fromLTWH(o.dx - 4, o.dy - 2, tp.width + 8, tp.height + 4),
          const Radius.circular(4),
        );
        canvas.drawRRect(r, Paint()..color = labelBackground);
        tp.paint(canvas, o);
      case PreviewPolyline(:final points, :final closed):
        if (points.length < 2) return;
        final path = Path()..moveTo(_s(points.first).dx, _s(points.first).dy);
        for (final q in points.skip(1)) {
          final o = _s(q);
          path.lineTo(o.dx, o.dy);
        }
        if (closed) path.close();
        canvas.drawPath(path, paint);
    }
  }

  void _trackLine(Canvas canvas, Size size, Point2 from, Point2 to) {
    final a = _s(from), b = _s(to);
    final d = b - a;
    if (d.distance == 0) return;
    final far = a + d / d.distance * (size.longestSide * 2);
    final paint = Paint()
      ..color = trackColour
      ..strokeWidth = 1;
    // Dotted, as tracking lines are.
    const dash = 4.0;
    final n = ((far - a).distance / (2 * dash)).floor();
    final step = (far - a) / (far - a).distance;
    for (var i = 0; i < n; ++i) {
      canvas.drawLine(a + step * (2 * i * dash), a + step * ((2 * i + 1) * dash), paint);
    }
  }

  void _marker(Canvas canvas, Offset c, SnapKind kind) {
    const r = 7.0;
    final paint = Paint()
      ..color = snapColour
      ..style = PaintingStyle.stroke
      ..strokeWidth = 2;
    switch (kind) {
      case SnapKind.endpoint:
        canvas.drawRect(Rect.fromCenter(center: c, width: 2 * r, height: 2 * r), paint);
      case SnapKind.midpoint:
        canvas.drawPath(
          Path()
            ..moveTo(c.dx, c.dy - r)
            ..lineTo(c.dx + r, c.dy + r * 0.8)
            ..lineTo(c.dx - r, c.dy + r * 0.8)
            ..close(),
          paint,
        );
      case SnapKind.centre:
        canvas.drawCircle(c, r, paint);
      case SnapKind.quadrant:
        canvas.drawPath(
          Path()
            ..moveTo(c.dx, c.dy - r)
            ..lineTo(c.dx + r, c.dy)
            ..lineTo(c.dx, c.dy + r)
            ..lineTo(c.dx - r, c.dy)
            ..close(),
          paint,
        );
      case SnapKind.intersection:
        canvas.drawLine(c.translate(-r, -r), c.translate(r, r), paint);
        canvas.drawLine(c.translate(-r, r), c.translate(r, -r), paint);
      case SnapKind.perpendicular:
        canvas.drawLine(c.translate(-r, r), c.translate(r, r), paint);
        canvas.drawLine(c.translate(-r, r), c.translate(-r, -r), paint);
        canvas.drawLine(c.translate(-r, 0), c.translate(0, 0), paint);
        canvas.drawLine(c.translate(0, 0), c.translate(0, r), paint);
      case SnapKind.tangent:
        canvas.drawCircle(c, r * 0.75, paint);
        canvas.drawLine(c.translate(-r, -r * 0.75), c.translate(r, -r * 0.75), paint);
      case SnapKind.insertion:
        canvas.drawPath(
          Path()
            ..moveTo(c.dx - r, c.dy - r)
            ..lineTo(c.dx, c.dy - r)
            ..lineTo(c.dx, c.dy)
            ..lineTo(c.dx + r, c.dy)
            ..lineTo(c.dx + r, c.dy + r)
            ..lineTo(c.dx - r, c.dy + r)
            ..close(),
          paint,
        );
      case SnapKind.node:
        canvas.drawCircle(c, r, paint);
        canvas.drawLine(c.translate(-r * 0.7, -r * 0.7), c.translate(r * 0.7, r * 0.7), paint);
        canvas.drawLine(c.translate(-r * 0.7, r * 0.7), c.translate(r * 0.7, -r * 0.7), paint);
      case SnapKind.nearest:
        canvas.drawPath(
          Path()
            ..moveTo(c.dx - r, c.dy - r)
            ..lineTo(c.dx + r, c.dy - r)
            ..lineTo(c.dx - r, c.dy + r)
            ..lineTo(c.dx + r, c.dy + r)
            ..close(),
          paint,
        );
      case SnapKind.grid:
        canvas.drawLine(c.translate(-r, 0), c.translate(r, 0), paint);
        canvas.drawLine(c.translate(0, -r), c.translate(0, r), paint);
    }
  }

  @override
  // The controller is mutable (cursor, snap, grips): it is cheap to paint, so always repaint.
  bool shouldRepaint(DraftOverlayPainter old) => true;
}

/// Angle (degrees, counter-clockwise from +x) and length from `a` to `b`, for the readout.
({double length, double angle}) polarOf(Point2 a, Point2 b) {
  final d = b - a;
  return (length: math.sqrt(d.x * d.x + d.y * d.y), angle: math.atan2(d.y, d.x) * 180 / math.pi);
}
