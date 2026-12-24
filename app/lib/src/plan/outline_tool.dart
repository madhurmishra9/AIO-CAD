// SPDX-License-Identifier: GPL-3.0-or-later
// Tools that draw an outline: the plot, slabs and roofs.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../draft/tools.dart';

/// The area of an outline, negative for a clockwise one.
double signedArea(List<Point2> v) {
  var a = 0.0;
  for (var i = 0; i < v.length; i++) {
    final p = v[i], q = v[(i + 1) % v.length];
    a += p.x * q.y - q.x * p.y;
  }
  return a / 2;
}

/// A rectangle from two corners, or with *Polygon* any outline of three or more corners.
abstract class OutlineTool extends DraftTool {
  OutlineTool(super.host);

  final _points = <Point2>[];
  bool _polygon = false;

  /// Nothing is drawn yet.
  bool get starting => _points.isEmpty;

  /// Asks for the first corner.
  String get promptFirst;

  /// The tool's own options, while nothing is drawn yet.
  List<ToolOption> get ownOptions => const [];

  /// One of [ownOptions] was chosen.
  void ownOption(String keyword) {}

  /// The outline is complete: anticlockwise, with the first two corners as its first edge.
  void make(List<Point2> outline);

  /// Ready for another one.
  void again() => _points.clear();

  @override
  String get prompt => starting
      ? promptFirst
      : _polygon
      ? l.promptPlotNext
      : l.promptPlotOpposite;
  @override
  List<ToolOption> get options => [
    if (starting) ...[ToolOption('Polygon', _polygon ? l.optionRectangle : l.optionPolygon), ...ownOptions],
    if (_polygon && _points.length >= 3) ToolOption('Close', l.optionClose),
    if (_polygon && !starting) ToolOption('Undo', l.optionUndo),
  ];
  @override
  Point2? get lastPoint => starting ? null : _points.last;

  void _make(List<Point2> v) => make(signedArea(v) < 0 ? [v[1], v[0], ...v.skip(2).toList().reversed] : v);

  @override
  void point(Point2 p) {
    if (!_polygon && !starting) {
      final a = _points.first;
      if (a.x == p.x || a.y == p.y) throw StateError(l.plotNeedsArea);
      final x0 = math.min(a.x, p.x), x1 = math.max(a.x, p.x), y0 = math.min(a.y, p.y), y1 = math.max(a.y, p.y);
      return _make([Point2(x0, y0), Point2(x1, y0), Point2(x1, y1), Point2(x0, y1)]);
    }
    _points.add(p);
  }

  void _close() {
    if (signedArea(_points).abs() < 1) throw StateError(l.plotNeedsArea);
    _make(List.of(_points));
  }

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      switch (o.keyword) {
        case 'Polygon':
          _polygon = !_polygon;
        case 'Close':
          _close();
        case 'Undo':
          _points.removeLast();
        default:
          ownOption(o.keyword);
      }
      return true;
    }
    return false;
  }

  @override
  void enter() {
    if (_polygon && _points.length >= 3) return _close();
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) {
    if (starting) return const [];
    if (!_polygon) {
      final a = _points.first;
      return [
        PreviewPolyline([a, Point2(cursor.x, a.y), cursor, Point2(a.x, cursor.y)], closed: true),
      ];
    }
    return [
      PreviewPolyline([..._points, cursor], closed: _points.length >= 2),
    ];
  }
}
