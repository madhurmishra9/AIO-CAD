// SPDX-License-Identifier: GPL-3.0-or-later
// Array (version 1.1): copies of the selected objects in rows and columns, or around a point. They are
// plain copies, made in one undo step.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import 'tools.dart';

/// What objects look like while they are moved, kept light: their lines, or boxes if there are many.
final class Ghost {
  Ghost(({Point2 min, Point2 max, List<List<Point2>> lines}) outline)
    : min = outline.min,
      max = outline.max,
      _lines = outline.lines,
      _points = outline.lines.fold(0, (n, l) => n + l.length);

  final Point2 min, max;
  final List<List<Point2>> _lines;
  final int _points;

  /// The most points that are drawn for each movement of the pointer.
  static const most = 20000;

  Point2 get centre => Point2((min.x + max.x) / 2, (min.y + max.y) / 2);
  List<Point2> get _box => [min, Point2(max.x, min.y), max, Point2(min.x, max.y), min];

  /// The objects at each of [maps].
  List<Preview> at(List<Affine2> maps) {
    final lines = _points * maps.length <= most ? _lines : [_box];
    return [
      for (final m in maps.take(most ~/ 5))
        for (final l in lines) PreviewPolyline([for (final p in l) m.apply(p)]),
    ];
  }
}

enum _Step { columns, rows, across, up, centre, count, angle }

class ArrayTool extends SelectionTool {
  ArrayTool(super.host) {
    if (!selecting) selected();
  }

  static int columns = 4, rows = 3, count = 6;
  static bool upright = false;

  _Step _step = _Step.columns;
  Ghost? _ghost;
  double _dx = 0;
  Point2 _centre = Point2.zero;

  @override
  DraftToolKind get kind => DraftToolKind.array;
  @override
  String get name => l.toolArray;
  @override
  String get prompt => selecting
      ? selectPrompt
      : switch (_step) {
          _Step.columns => l.promptArrayColumns(columns),
          _Step.rows => l.promptArrayRows(rows),
          _Step.across => l.promptArrayAcross,
          _Step.up => l.promptArrayUp,
          _Step.centre => l.promptArrayCentre,
          _Step.count => l.promptArrayCount(count),
          _Step.angle => l.promptArrayAngle,
        };

  @override
  List<ToolOption> get options => selecting
      ? const []
      : switch (_step) {
          _Step.columns => [ToolOption('Around', l.optionAroundPoint)],
          _Step.count || _Step.angle => [
            upright ? ToolOption('Turn', l.optionTurnCopies) : ToolOption('Upright', l.optionKeepUpright),
          ],
          _ => const [],
        };

  bool get _spacing => _step == _Step.across || _step == _Step.up;

  @override
  Point2? get lastPoint => _spacing && !selecting ? _ghost?.min : null;
  @override
  bool get tracks => _spacing;
  @override
  bool get snaps => _spacing || _step == _Step.centre;

  @override
  ExprExpect get valueExpect => switch (_step) {
    _Step.columns || _Step.rows || _Step.count => ExprExpect.number,
    _Step.angle => ExprExpect.angle,
    _ => ExprExpect.length,
  };

  @override
  void selected() {
    final outline = doc.outline(objects);
    if (outline == null) return finish();
    _ghost = Ghost(outline);
  }

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      if (o.keyword == 'Around') {
        _step = _Step.centre;
      } else {
        upright = !upright;
      }
      return true;
    }
    return false;
  }

  int _whole(double v, int least) {
    if (v != v.roundToDouble() || v < least || v > 100000) throw StateError(l.arrayWhole(least));
    return v.round();
  }

  @override
  void value(double v, Point2 cursor) {
    if (selecting) return;
    switch (_step) {
      case _Step.columns:
        columns = _whole(v, 1);
        _step = _Step.rows;
      case _Step.rows:
        final n = _whole(v, 1);
        if (columns * n < 2) throw StateError(l.arrayTwo);
        rows = n;
        _step = columns > 1 ? _Step.across : _Step.up;
      case _Step.across:
        if (v == 0) throw StateError(l.arraySpacing);
        _dx = v;
        rows > 1 ? _step = _Step.up : _make(_grid(v, 0));
      case _Step.up:
        if (v == 0) throw StateError(l.arraySpacing);
        _make(_grid(_dx, v));
      case _Step.centre:
        super.value(v, cursor);
      case _Step.count:
        count = _whole(v, 2);
        _step = _Step.angle;
      case _Step.angle:
        if (v == 0) throw StateError(l.arrayAngle);
        _make(_around(v));
    }
  }

  @override
  void enter() {
    if (selecting) return super.enter();
    switch (_step) {
      case _Step.columns:
        value(columns.toDouble(), Point2.zero);
      case _Step.rows:
        value(rows.toDouble(), Point2.zero);
      case _Step.count:
        value(count.toDouble(), Point2.zero);
      case _Step.angle:
        value(360, Point2.zero);
      case _Step.across || _Step.up || _Step.centre:
        finish();
    }
  }

  /// Typed as "100,50", the spacing itself; clicked, the place of the next copy's lower left corner.
  @override
  void typedPoint(Point2 p) => _spacing ? _space(p) : point(p);

  @override
  void point(Point2 p) {
    if (selecting) return;
    if (_step == _Step.centre) {
      _centre = p;
      _step = _Step.count;
    } else if (_spacing) {
      _space(p - _ghost!.min);
    }
  }

  void _space(Point2 d) {
    final dx = _step == _Step.across ? d.x : _dx;
    if ((columns > 1 && dx == 0) || (rows > 1 && d.y == 0)) throw StateError(l.arraySpacing);
    _make(_grid(dx, d.y));
  }

  List<Affine2> _grid(double dx, double dy) => [
    for (var r = 0; r < rows; ++r)
      for (var c = 0; c < columns; ++c)
        if (r + c > 0) Affine2.translate(Point2(c * dx, r * dy)),
  ];

  List<Affine2> _around(double degrees) {
    final step = degrees.abs() == 360 ? degrees / count : degrees / (count - 1);
    final base = _ghost!.centre;
    return [
      for (var i = 1; i < count; ++i)
        if (Affine2.rotate(i * step * math.pi / 180, _centre) case final m)
          upright ? Affine2.translate(m.apply(base) - base) : m,
    ];
  }

  void _make(List<Affine2> maps) {
    final ids = objects;
    host.session.edit(name, () => doc.array(ids, maps));
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final g = _ghost;
    if (g == null || selecting) return const [];
    switch (_step) {
      case _Step.across || _Step.up:
        final d = cursor - g.min;
        if (columns * rows > Ghost.most) return const [];
        return g.at(_grid(_step == _Step.across ? d.x : _dx, d.y));
      case _Step.count || _Step.angle:
        return [PreviewMark(_centre), if (count <= Ghost.most) ...g.at(_around(360))];
      case _Step.columns || _Step.rows || _Step.centre:
        return const [];
    }
  }
}
