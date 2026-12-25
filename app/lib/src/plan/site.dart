// SPDX-License-Identifier: GPL-3.0-or-later
// Site tools (M3): the plot boundary, its setbacks and north. The plot's first edge is its front
// (the road side); its facing, such as west-facing, is the compass direction that edge faces,
// so choosing a facing turns north (the document's north_angle).
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../../l10n/app_localizations.dart';
import '../draft/tools.dart';
import '../model/units.dart';

/// The eight compass directions, and each one's angle from north, anticlockwise (degrees).
const compass = {
  'north': 0.0,
  'north_west': 45.0,
  'west': 90.0,
  'south_west': 135.0,
  'south': 180.0,
  'south_east': 225.0,
  'east': 270.0,
  'north_east': 315.0,
};

String compassLabel(AppLocalizations l, String c) => switch (c) {
  'north' => l.compassNorth,
  'north_east' => l.compassNorthEast,
  'east' => l.compassEast,
  'south_east' => l.compassSouthEast,
  'south' => l.compassSouth,
  'south_west' => l.compassSouthWest,
  'west' => l.compassWest,
  _ => l.compassNorthWest,
};

/// The document's plot, or 0.
int plotOf(AiocadDocument doc) {
  final plots = doc.list('plot');
  return plots.isEmpty ? 0 : plots.last;
}

/// The direction the plot's front edge (its first) faces, outward, in degrees from +X (0–360).
double frontFacingAngle(List<Point2> v) {
  final a = v[0], b = v[1];
  final dx = b.x - a.x, dy = b.y - a.y;
  // Outward is to the right of an anticlockwise boundary's edges, to the left of a clockwise one's.
  final ccw = signedArea(v) > 0;
  final nx = ccw ? dy : -dy, ny = ccw ? -dx : dx;
  return _norm(math.atan2(ny, nx) * 180 / math.pi);
}

double _norm(double deg) => ((deg % 360) + 360) % 360;

/// The compass direction the plot faces, given north.
String facingOf(List<Point2> plot, double northAngle) {
  final rel = _norm(frontFacingAngle(plot) - northAngle);
  var best = 'north';
  var bestDiff = double.infinity;
  for (final MapEntry(:key, :value) in compass.entries) {
    final d = (_norm(rel - value + 180) - 180).abs();
    if (d < bestDiff) {
      best = key;
      bestDiff = d;
    }
  }
  return best;
}

/// The north angle that makes the plot face [facing].
double northFor(List<Point2> plot, String facing) => _norm(frontFacingAngle(plot) - compass[facing]!);

List<Point2> plotVertices(AiocadDocument doc, int plot) => [
  for (final p in doc.getPoints(plot, 'vertices')) Point2(p.x, p.y),
];

/// What an edge of the plot is called: front, right side, rear and left side for four edges
/// (anticlockwise from the front), else by number.
String plotEdgeLabel(AppLocalizations l, int edge, int count) => count == 4
    ? [l.edgeFront, l.edgeRight, l.edgeRear, l.edgeLeft][edge]
    : edge == 0
    ? l.edgeFront
    : l.edgeNumber(edge + 1);

/// Plot: the first edge (the first two corners; a rectangle's bottom) is the front.
class PlotTool extends OutlineTool {
  PlotTool(super.host) {
    if (plotOf(doc) != 0) throw StateError(l.plotExists);
  }

  @override
  DraftToolKind get kind => DraftToolKind.plot;
  @override
  String get name => l.toolPlot;
  @override
  String get promptFirst => l.promptPlotFirst;

  @override
  void make(List<Point2> outline) {
    create('plot', (id) {
      doc.setPoints(id, 'vertices', [for (final p in outline) PointW(p.x, p.y, 0)]);
      doc.setRef(id, 'owner', EntityRef.none); // the ground is where the ground floor is
    });
    finish();
  }
}

/// Setbacks: type each edge's setback in turn, from the front; *Skip* keeps an edge's.
class SetbacksTool extends DraftTool {
  SetbacksTool(super.host) : plot = plotOf(host.session.document) {
    if (plot == 0) throw StateError(l.setbacksNeedPlot);
  }

  final int plot;
  int _edge = 0;

  List<Point2> get _v => plotVertices(doc, plot);
  String get _units => host.session.units;

  List<double> get _setbacks {
    final s = doc.getNumbers(plot, 'setbacks');
    return s.length == _v.length ? s : List.filled(_v.length, 0);
  }

  @override
  DraftToolKind get kind => DraftToolKind.setbacks;
  @override
  String get name => l.toolSetbacks;
  @override
  String get prompt => l.promptSetback(
    plotEdgeLabel(l, _edge, _v.length),
    '${formatLength(_setbacks[_edge], _units)} ${unitSuffix(_units)}'.trim(),
  );
  @override
  List<ToolOption> get options => [ToolOption('Skip', l.optionSkip)];
  @override
  Point2? get lastPoint => null;
  @override
  bool get snaps => false;

  void _next() {
    if (++_edge >= _v.length) finish();
  }

  @override
  void point(Point2 p) {}

  @override
  void value(double v, Point2 cursor) {
    if (!(v >= 0)) throw StateError(l.setbackNotNegative);
    final s = List.of(_setbacks);
    s[_edge] = v;
    host.session.edit(l.toolSetbacks, () => doc.setNumbers(plot, 'setbacks', s));
    _next();
  }

  @override
  bool option(String text) {
    if (!options.first.matches(text)) return false;
    _next();
    return true;
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final v = _v;
    if (_edge >= v.length) return const [];
    return [PreviewLine(v[_edge], v[(_edge + 1) % v.length])];
  }
}

/// North: place the arrow, then point north or type its angle (degrees from +X; 90 is up).
class NorthTool extends DraftTool {
  NorthTool(super.host);

  Point2? _at;

  @override
  DraftToolKind get kind => DraftToolKind.north;
  @override
  String get name => l.toolNorth;
  @override
  String get prompt => _at == null ? l.promptNorthPosition : l.promptNorthDirection;
  @override
  List<ToolOption> get options => [if (_at != null) ToolOption('Up', l.optionUp)];
  @override
  Point2? get lastPoint => _at;
  @override
  ExprExpect get valueExpect => _at == null ? ExprExpect.length : ExprExpect.angle;

  void _make(double angle) {
    final at = _at!;
    host.session.edit(l.toolNorth, () {
      final id = doc.createEntity('north_arrow');
      doc.setPoint(id, 'position', at);
      doc.setNumber(AC_ENTITY_DOCUMENT, 'north_angle', _norm(angle));
      return id;
    });
    finish();
  }

  @override
  void point(Point2 p) {
    final at = _at;
    if (at == null) {
      _at = p;
      return;
    }
    if (p == at) return;
    _make(math.atan2(p.y - at.y, p.x - at.x) * 180 / math.pi);
  }

  @override
  void value(double v, Point2 cursor) {
    if (_at == null) return super.value(v, cursor);
    _make(v);
  }

  @override
  bool option(String text) {
    if (_at == null || !ToolOption('Up', l.optionUp).matches(text)) return false;
    _make(90);
    return true;
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final at = _at;
    if (at == null) return [PreviewCircle(cursor, 500)];
    return [PreviewCircle(at, 500), PreviewLine(at, cursor)];
  }
}

/// Auto dimensions: switches the plan's automatic dimension strings on or off (one undo step).
class AutoDimensionsTool extends DraftTool {
  AutoDimensionsTool(super.host) {
    final on = doc.getBool(AC_ENTITY_DOCUMENT, 'auto_dimensions');
    host.session.edit(
      on ? l.opAutoDimensionsOff : l.opAutoDimensionsOn,
      () => doc.setBool(AC_ENTITY_DOCUMENT, 'auto_dimensions', !on),
    );
    finish();
  }

  @override
  DraftToolKind get kind => DraftToolKind.autoDimensions;
  @override
  String get name => l.toolAutoDimensions;
  @override
  String get prompt => '';
  @override
  Point2? get lastPoint => null;
  @override
  void point(Point2 p) {}
  @override
  List<Preview> preview(Point2 cursor) => const [];
}
