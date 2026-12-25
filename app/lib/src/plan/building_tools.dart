// SPDX-License-Identifier: GPL-3.0-or-later
// What makes a building of floors (ADR-023): stairs, beams, slabs and roofs.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../../l10n/app_localizations.dart';
import '../draft/tools.dart';
import '../model/units.dart';

String stairKindLabel(AppLocalizations l, String kind) => switch (kind) {
  'l' => l.stairL,
  'u' => l.stairU,
  _ => l.stairStraight,
};

String roofKindLabel(AppLocalizations l, String kind) => switch (kind) {
  'flat' => l.roofFlat,
  'shed' => l.roofShed,
  'gable' => l.roofGable,
  _ => l.roofHip,
};

const stairKinds = ['straight', 'l', 'u'];
const roofKinds = ['hip', 'gable', 'shed', 'flat'];

String _next(List<String> all, String now) => all[(all.indexOf(now) + 1) % all.length];

/// "18 steps of 175 mm, 250 mm deep", and why that isn't comfortable.
String stairText(AppLocalizations l, StairInfo info, double going, String units) {
  String length(double mm) => '${formatLength(mm, units)} ${unitSuffix(units)}'.trim();
  final text = l.stairInfo(info.rises, length(info.rise), length(going));
  return info.warning.isEmpty ? text : '$text\n${info.warning}';
}

/// Stairs: click the middle of the first step's edge, then the way up. As many steps as the storey is
/// high; the slab above opens by itself.
class StairTool extends DraftTool {
  StairTool(super.host);

  static String _kind = 'straight', _turn = 'left';
  double _width = 900;
  Point2? _at;
  StairInfo? _info;

  String get _units => host.session.units;

  @override
  DraftToolKind get kind => DraftToolKind.stair;
  @override
  String get name => l.toolStair;
  @override
  String get prompt => _at == null ? l.promptStair : l.promptStairWay;
  @override
  String get info {
    final what = _kind == 'straight'
        ? stairKindLabel(l, _kind)
        : '${stairKindLabel(l, _kind)}, ${_turn == 'left' ? l.stairLeft : l.stairRight}';
    return '$what · ${formatLength(_width, _units)} ${unitSuffix(_units)}\n${stairText(l, _worked, 250, _units)}';
  }

  @override
  List<ToolOption> get options => [
    ToolOption('Shape', l.optionShape),
    if (_kind != 'straight') ToolOption('Turn', l.optionTurn),
  ];
  @override
  Point2? get lastPoint => _at;

  Map<String, Object> get _properties => {'kind': _kind, 'turn': _turn, 'width': _width};

  /// The stair at the origin, going up along +X.
  StairInfo get _worked => _info ??= doc.stairInfo(floor: host.session.floor, properties: _properties);

  void _place(Point2 at, double degrees) {
    create('stair', (id) {
      doc.setString(id, 'kind', _kind);
      doc.setString(id, 'turn', _turn);
      doc.setNumber(id, 'width', _width);
      doc.setPoint(id, 'position', at);
      doc.setNumber(id, 'rotation', (degrees % 360 + 360) % 360);
    });
    _at = null;
  }

  @override
  void point(Point2 p) {
    final at = _at;
    if (at == null) {
      _at = p;
      return;
    }
    if (p.x == at.x && p.y == at.y) throw StateError(l.draftNeedDirection);
    _place(at, math.atan2(p.y - at.y, p.x - at.x) * 180 / math.pi);
  }

  @override
  ExprExpect get valueExpect => _at == null ? ExprExpect.length : ExprExpect.angle;

  /// A typed number is the width, or then the direction in degrees.
  @override
  void value(double v, Point2 cursor) {
    if (_at case final at?) return _place(at, v);
    if (!(v > 0)) throw StateError(l.columnSizePositive);
    _width = v;
    _info = null;
  }

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      o.keyword == 'Shape' ? _kind = _next(stairKinds, _kind) : _turn = _turn == 'left' ? 'right' : 'left';
      _info = null;
      return true;
    }
    return false;
  }

  @override
  void cancel() {
    if (_at == null) return finish();
    _at = null;
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final at = _at ?? cursor, d = _at == null ? const Point2(1, 0) : cursor - at;
    final len = math.sqrt(d.x * d.x + d.y * d.y);
    if (len == 0) return const [];
    final u = d * (1 / len);
    Point2 world(Point2 p) => Point2(at.x + p.x * u.x - p.y * u.y, at.y + p.x * u.y + p.y * u.x);
    return [
      for (final step in _worked.steps) PreviewPolyline([for (final p in step) world(p)], closed: true),
      PreviewPolyline([for (final p in _worked.path) world(p)]),
    ];
  }
}

/// Beams under the slab above, from end to end.
class BeamTool extends DraftTool {
  BeamTool(super.host);

  double _width = 230, _depth = 450;
  String? _asking;
  Point2? _from;

  String get _units => host.session.units;
  String _length(double mm) => '${formatLength(mm, _units)} ${unitSuffix(_units)}'.trim();

  @override
  DraftToolKind get kind => DraftToolKind.beam;
  @override
  String get name => l.toolBeam;
  @override
  String get prompt => switch (_asking) {
    'Width' => l.promptBeamWidth,
    'Depth' => l.promptBeamDepth,
    _ => _from == null ? l.promptBeam : l.promptBeamEnd,
  };
  @override
  String get info => l.beamInfo(_length(_width), _length(_depth));
  @override
  List<ToolOption> get options => [ToolOption('Width', l.propWidth), ToolOption('Depth', l.propDepth)];
  @override
  Point2? get lastPoint => _asking != null ? null : _from;

  @override
  void point(Point2 p) {
    _asking = null;
    final a = _from;
    if (a == null) {
      _from = p;
      return;
    }
    if (a.x == p.x && a.y == p.y) return;
    create('beam', (id) {
      doc.setPoint(id, 'start', a);
      doc.setPoint(id, 'end', p);
      doc.setNumber(id, 'width', _width);
      doc.setNumber(id, 'depth', _depth);
    });
    _from = null;
  }

  @override
  void value(double v, Point2 cursor) {
    if (_asking == null) return super.value(v, cursor);
    if (!(v > 0)) throw StateError(l.columnSizePositive);
    _asking == 'Width' ? _width = v : _depth = v;
    _asking = null;
  }

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      _asking = o.keyword;
      return true;
    }
    return false;
  }

  @override
  void cancel() {
    if (_asking == null && _from == null) return finish();
    _asking != null ? _asking = null : _from = null;
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final a = _from;
    if (a == null) return const [];
    final d = cursor - a, len = math.sqrt(d.x * d.x + d.y * d.y);
    if (len == 0) return const [];
    final n = Point2(-d.y, d.x) * (_width / 2 / len);
    return [
      PreviewPolyline([a + n, a - n, cursor - n, cursor + n], closed: true),
      PreviewLabel((a + cursor) * 0.5, _length(len)),
    ];
  }
}

/// Slabs beside a floor's own: balconies, or with *Opening* a hole in the floor.
class SlabTool extends OutlineTool {
  SlabTool(super.host);

  bool _opening = false;

  @override
  DraftToolKind get kind => DraftToolKind.slab;
  @override
  String get name => l.toolSlab;
  @override
  String get promptFirst => _opening ? l.promptSlabOpening : l.promptSlab;
  @override
  String get info => _opening ? l.slabOpening : l.typeSlab;
  @override
  List<ToolOption> get ownOptions => [ToolOption('Opening', _opening ? l.typeSlab : l.slabOpening)];
  @override
  void ownOption(String keyword) => _opening = !_opening;

  @override
  void make(List<Point2> outline) {
    create('slab', (id) {
      doc.setPoints(id, 'vertices', [for (final p in outline) PointW(p.x, p.y, 0)]);
      doc.setBool(id, 'opening', _opening);
      doc.setNumber(id, 'thickness', doc.floors.firstWhere((f) => f.id == host.session.floor).slab);
    });
    again();
  }
}

/// Roofs: Enter covers all the walls of the floor, and the roof then follows them; or draw an outline.
class RoofTool extends OutlineTool {
  RoofTool(super.host);

  static String _kind = 'hip';
  double _pitch = 30;

  @override
  DraftToolKind get kind => DraftToolKind.roof;
  @override
  String get name => l.toolRoof;
  @override
  String get promptFirst => l.promptRoof;
  @override
  String get info => _kind == 'flat'
      ? roofKindLabel(l, _kind)
      : l.roofInfo(roofKindLabel(l, _kind), formatNumber(_pitch));
  @override
  List<ToolOption> get ownOptions => [ToolOption('Walls', l.optionWalls), ToolOption('Shape', l.optionShape)];

  @override
  void ownOption(String keyword) => keyword == 'Walls' ? _cover() : _kind = _next(roofKinds, _kind);

  void _cover() {
    if (wallsOf(doc, host.session.floor).isEmpty) throw StateError(l.roofNeedsWalls);
    make(const []);
  }

  @override
  ExprExpect get valueExpect => starting ? ExprExpect.angle : ExprExpect.length;

  /// A number typed before the outline is the pitch in degrees.
  @override
  void value(double v, Point2 cursor) {
    if (!starting) return super.value(v, cursor);
    if (!(v > 0 && v <= 80)) throw StateError(l.roofPitchRange);
    _pitch = v;
  }

  @override
  void enter() => starting ? _cover() : super.enter();

  @override
  void make(List<Point2> outline) {
    final id = create('roof', (id) {
      doc.setString(id, 'kind', _kind);
      doc.setNumber(id, 'pitch', _pitch);
      doc.setPoints(id, 'vertices', [for (final p in outline) PointW(p.x, p.y, 0)]);
    });
    host.session.selected = id;
    finish();
  }
}

/// The edge of an outline nearest to a point.
int nearestEdge(List<Point2> v, Point2 p) {
  var best = 0;
  var least = double.infinity;
  for (var i = 0; i < v.length; ++i) {
    final a = v[i], d = v[(i + 1) % v.length] - a;
    final along = ((p - a).x * d.x + (p - a).y * d.y) / math.max(d.x * d.x + d.y * d.y, 1e-9);
    final off = p - (a + d * along.clamp(0.0, 1.0));
    final far = off.x * off.x + off.y * off.y;
    if (far < least) (best, least) = (i, far);
  }
  return best;
}

/// Makes edges of a roof's outline gables, or slopes again: click them.
class GableTool extends DraftTool {
  GableTool(super.host) : roof = host.session.selected ?? 0 {
    if (roof == 0 || doc.entityType(roof) != 'roof') throw StateError(l.gableNeedsRoof);
  }

  final int roof;

  @override
  DraftToolKind get kind => DraftToolKind.gable;
  @override
  String get name => l.toolGable;
  @override
  String get prompt => l.promptGable;
  @override
  Point2? get lastPoint => null;
  @override
  bool get snaps => false;

  List<Point2> _outline() {
    final own = doc.getPoints(roof, 'vertices');
    if (own.isNotEmpty) return [for (final p in own) Point2(p.x, p.y)];
    final walls = doc.roofInfo(roof).walls;
    if (walls.length != 1) throw StateError(l.gableNeedsOutline);
    return walls.single;
  }

  @override
  void point(Point2 p) {
    if (!doc.exists(roof)) return finish();
    final outline = _outline(), edge = nearestEdge(outline, p);
    final set = {
      if (doc.getString(roof, 'kind') == 'gable')
        for (final g in doc.getNumbers(roof, 'gables')) g.round(),
    };
    set.contains(edge) ? set.remove(edge) : set.add(edge);
    host.session.edit(name, () {
      // The edges are counted along an outline of its own: it no longer follows the walls.
      if (doc.getPoints(roof, 'vertices').isEmpty) {
        doc.setPoints(roof, 'vertices', [for (final q in outline) PointW(q.x, q.y, 0)]);
      }
      doc.setString(roof, 'kind', set.isEmpty ? 'hip' : 'gable');
      doc.setNumbers(roof, 'gables', [for (final g in set.toList()..sort()) g.toDouble()]);
    });
  }

  @override
  void value(double v, Point2 cursor) => throw StateError(prompt);

  @override
  List<Preview> preview(Point2 cursor) {
    if (!doc.exists(roof)) return const [];
    final List<Point2> v;
    try {
      v = _outline();
    } on StateError {
      return const [];
    }
    final i = nearestEdge(v, cursor);
    return [PreviewPolyline(v, closed: true), PreviewLine(v[i], v[(i + 1) % v.length], strong: true)];
  }
}
