// SPDX-License-Identifier: GPL-3.0-or-later
// Plan mode tools (M3 step 8): Wall, Door, Window, Opening and Column. They run in the Draft
// tool framework (points, typed values, options, one transaction per object) and create the
// semantic plan objects the engine builds walls, joins and symbols from (ADR-019).
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../../l10n/app_localizations.dart';
import '../draft/tools.dart';
import '../model/units.dart';

double _dist(Point2 a, Point2 b) => math.sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));

/// Ends of walls closer than this meet at one node (the engine's joining tolerance).
const nodeTolerance = 1.0;

/// Default clearance between an opening and the inside corner of its wall (mm).
const cornerClearance = 100.0;

/// A wall as the tools see it: its drawn line, and the body's faces as offsets to its left.
final class WallInfo {
  WallInfo(this.id, this.a, this.b, this.thickness, this.justification);

  final int id;
  final Point2 a, b;
  final double thickness;
  final String justification;

  double get length => _dist(a, b);
  Point2 get u {
    final l = length;
    return l == 0 ? const Point2(1, 0) : (b - a) * (1 / l);
  }

  /// The unit normal to the left of a→b.
  Point2 get n => Point2(-u.y, u.x);

  /// The faces' offsets along [n] from the drawn line (left face first).
  (double, double) get faces => switch (justification) {
    'left' => (thickness, 0),
    'right' => (0, -thickness),
    _ => (thickness / 2, -thickness / 2),
  };

  double get middle => (faces.$1 + faces.$2) / 2;

  /// The point at `along` from the start, `across` to the left of the drawn line.
  Point2 at(double along, double across) => a + u * along + n * across;

  /// The body's outline (four corners).
  List<Point2> get outline => [at(0, faces.$1), at(length, faces.$1), at(length, faces.$2), at(0, faces.$2)];

  /// Where `p` projects onto the line (from the start) and how far it is from the body's middle.
  ({double along, double off}) locate(Point2 p) {
    final d = p - a;
    return (along: d.x * u.x + d.y * u.y, off: d.x * n.x + d.y * n.y - middle);
  }

  static WallInfo of(AiocadDocument doc, int id) => WallInfo(
    id,
    doc.getPoint(id, 'start'),
    doc.getPoint(id, 'end'),
    doc.getNumber(id, 'thickness'),
    doc.getString(id, 'justification'),
  );
}

/// The walls of a floor: a level's, or with 0 the ground floor's.
List<WallInfo> wallsOf(AiocadDocument doc, int floor) => [
  for (final id in doc.listIn('wall', floor)) WallInfo.of(doc, id),
];

/// The wall of a floor whose body is under `p`, within `tolerance` of its faces, nearest first.
WallInfo? wallAt(AiocadDocument doc, int floor, Point2 p, double tolerance) {
  WallInfo? best;
  var bestOff = double.infinity;
  for (final w in wallsOf(doc, floor)) {
    if (w.length == 0) continue;
    final loc = w.locate(p);
    if (loc.along < -tolerance || loc.along > w.length + tolerance) continue;
    final off = loc.off.abs() - w.thickness / 2;
    if (off <= tolerance && off < bestOff) {
      best = w;
      bestOff = off;
    }
  }
  return best;
}

/// The thickest other wall with an end at `p`: an opening keeps clear of its face.
double joinedThickness(List<WallInfo> walls, int except, Point2 p) {
  var t = 0.0;
  for (final w in walls) {
    if (w.id == except) continue;
    if (_dist(w.a, p) <= nodeTolerance || _dist(w.b, p) <= nodeTolerance) t = math.max(t, w.thickness);
  }
  return t;
}

/// The offsets an opening of `width` snaps to on wall `w`: its centre, and a clearance from the
/// inside corner at either end.
List<double> openingSnaps(List<WallInfo> walls, WallInfo w, double width) {
  final startClear = joinedThickness(walls, w.id, w.a) / 2 + cornerClearance + width / 2;
  final endClear = joinedThickness(walls, w.id, w.b) / 2 + cornerClearance + width / 2;
  return [w.length / 2, startClear, w.length - endClear];
}

/// The other walls' ends of a floor at node `p` (to move with a wall end's grip): (wall, 'start'|'end').
List<(int, String)> endsAt(AiocadDocument doc, int floor, Point2 p, {int except = 0}) => [
  for (final w in wallsOf(doc, floor))
    if (w.id != except) ...[
      if (_dist(w.a, p) <= nodeTolerance) (w.id, 'start'),
      if (_dist(w.b, p) <= nodeTolerance) (w.id, 'end'),
    ],
];

/// The document variable `name`, or 0 if it doesn't exist.
int variableNamed(AiocadDocument doc, String name) {
  for (final v in doc.list('variable')) {
    if (doc.entityName(v) == name) return v;
  }
  return 0;
}

/// Wall thickness presets: exterior and interior walls (M3 plan, "Wall tool"). A document gets
/// them as variables the first time a wall is drawn with them, so walls follow a change.
const wallPresets = ['wall_ext', 'wall_int'];

/// The preset's default expression: 9 in and 4.5 in in inch documents, else 230 mm and 115 mm.
String presetExpression(String name, String units) {
  final inch = units == 'in' || units == 'ft-in';
  return switch (name) {
    'wall_ext' => inch ? '9in' : '230mm',
    _ => inch ? '4.5in' : '115mm',
  };
}

/// The preset's thickness in mm (the variable's value, or its default).
double presetThickness(AiocadDocument doc, String name, String units) {
  final v = variableNamed(doc, name);
  if (v != 0) return doc.getNumber(v, 'value');
  final inch = units == 'in' || units == 'ft-in';
  return switch (name) {
    'wall_ext' => inch ? 9 * 25.4 : 230,
    _ => inch ? 4.5 * 25.4 : 115,
  };
}

/// Walls along a chain of points, each its own object and undo step (as the Line tool).
class WallTool extends DraftTool {
  WallTool(super.host);

  final _points = <Point2>[];
  final _created = <int>[];
  String _preset = 'wall_ext';
  double? _thickness; // typed: overrides the preset
  bool _askingThickness = false;
  String _justification = 'centre';

  String get _units => host.session.units;
  double get thickness => _thickness ?? presetThickness(doc, _preset, _units);

  @override
  DraftToolKind get kind => DraftToolKind.wall;
  @override
  String get name => l.toolWall;
  @override
  String get prompt => _askingThickness
      ? l.promptWallThickness
      : _points.isEmpty
      ? l.promptWallStart
      : l.promptNextPoint;
  @override
  String? get info => l.wallInfo(
    '${formatLength(thickness, _units)} ${unitSuffix(_units)}',
    _thickness == null ? _preset : l.wallTyped,
    switch (_justification) {
      'left' => l.justifyLeft,
      'right' => l.justifyRight,
      _ => l.justifyCentre,
    },
  );
  @override
  List<ToolOption> get options => [
    ToolOption('Exterior', l.optionExterior),
    ToolOption('Interior', l.optionInterior),
    ToolOption('Thickness', l.optionThickness),
    ToolOption('Justify', l.optionJustify),
    if (_created.length >= 2) ToolOption('Close', l.optionClose),
    if (_points.isNotEmpty) ToolOption('Undo', l.optionUndo),
  ];
  @override
  Point2? get lastPoint => _points.isEmpty ? null : _points.last;

  @override
  void point(Point2 p) {
    if (_askingThickness) throw StateError(l.promptWallThickness);
    if (_points.isNotEmpty) {
      if (_dist(p, _points.last) < nodeTolerance) return; // a wall needs a length
      final a = _points.last;
      _created.add(
        create('wall', (id) {
          doc.setPoint(id, 'start', a);
          doc.setPoint(id, 'end', p);
          doc.setString(id, 'justification', _justification);
          doc.setNumber(id, 'height', 0); // up to the slab above
          final t = _thickness;
          if (t != null) {
            doc.setNumber(id, 'thickness', t);
          } else {
            if (variableNamed(doc, _preset) == 0) {
              final v = doc.createEntity('variable', name: _preset);
              doc.setString(v, 'expression', presetExpression(_preset, _units));
            }
            doc.setExpression(id, 'thickness', _preset);
          }
        }),
      );
    }
    _points.add(p);
  }

  @override
  void value(double v, Point2 cursor) {
    if (_askingThickness) {
      if (!(v > 0)) throw StateError(l.wallThicknessPositive);
      _thickness = v;
      _askingThickness = false;
      return;
    }
    super.value(v, cursor);
  }

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      switch (o.keyword) {
        case 'Exterior' || 'Interior':
          _preset = o.keyword == 'Exterior' ? 'wall_ext' : 'wall_int';
          _thickness = null;
        case 'Thickness':
          _askingThickness = true;
        case 'Justify':
          _justification = switch (_justification) {
            'centre' => 'left',
            'left' => 'right',
            _ => 'centre',
          };
        case 'Close':
          point(_points.first);
          finish();
        case 'Undo':
          if (_created.isNotEmpty) {
            _created.removeLast();
            host.session.undo();
          }
          _points.removeLast();
      }
      return true;
    }
    return false;
  }

  @override
  void cancel() {
    if (_askingThickness) {
      _askingThickness = false;
      return;
    }
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) {
    if (_points.isEmpty || _askingThickness) return const [];
    final a = _points.last;
    if (_dist(a, cursor) < nodeTolerance) return const [];
    final w = WallInfo(0, a, cursor, thickness, _justification);
    final mid = (a + cursor) * 0.5;
    return [
      PreviewLine(a, cursor),
      PreviewPolyline(w.outline, closed: true),
      PreviewLabel(mid, '${formatLength(w.length, _units)} ${unitSuffix(_units)}'),
    ];
  }
}

/// The kinds each opening tool places, the first by default; option Type cycles them.
const openingKinds = {
  DraftToolKind.door: ['door', 'double_door', 'sliding_door'],
  DraftToolKind.window: ['window', 'sliding_window', 'fixed_window', 'ventilator'],
  DraftToolKind.opening: ['opening'],
};

/// Width, height and sill of a new opening of `kind` (mm).
(double, double, double) openingDefaults(String kind) => switch (kind) {
  'door' => (900, 2100, 0),
  'double_door' => (1500, 2100, 0),
  'sliding_door' => (1800, 2100, 0),
  'window' || 'sliding_window' || 'fixed_window' => (1200, 1200, 900),
  'ventilator' => (600, 450, 1800),
  _ => (900, 2100, 0),
};

/// Doors, windows and plain openings: the opening follows the cursor along the wall under it,
/// snapping to the wall's centre and a clearance from its corners; a click places it. It opens
/// to the side of the wall the cursor is on; Flip moves the hinge to the other end.
class OpeningTool extends DraftTool {
  OpeningTool(super.host, this.kind) : _kind = openingKinds[kind]!.first {
    _resetSizes();
  }

  @override
  final DraftToolKind kind;
  String _kind;
  late double _width, _height, _sill;
  bool _flipHinge = false, _flipSide = false;
  int _placed = 0;

  /// Snap distance on screen (logical pixels).
  static const snapPixels = 12.0;

  void _resetSizes() {
    final (w, h, sill) = openingDefaults(_kind);
    _width = w;
    _height = h;
    _sill = sill;
  }

  String get _units => host.session.units;

  @override
  String get name => switch (kind) {
    DraftToolKind.door => l.toolDoor,
    DraftToolKind.window => l.toolWindow,
    _ => l.toolOpening,
  };
  @override
  String get prompt => l.promptOpeningWall;
  @override
  String? get info =>
      l.openingInfo(openingKindLabel(l, _kind), '${formatLength(_width, _units)} ${unitSuffix(_units)}');
  @override
  List<ToolOption> get options => [
    if (openingKinds[kind]!.length > 1) ToolOption('Type', l.optionType),
    if (kind != DraftToolKind.opening) ToolOption('Flip', l.optionFlip),
    if (kind != DraftToolKind.opening) ToolOption('Swing', l.optionSwing),
  ];
  @override
  Point2? get lastPoint => null;
  @override
  bool get snaps => false;

  /// Where an opening would go for the cursor at `p`, or null off every wall.
  ({WallInfo wall, double offset, String side, String hinge})? placement(Point2 p) {
    final tol = host.pixelSize * snapPixels;
    final w = wallAt(doc, host.session.floor, p, tol);
    if (w == null) return null;
    final loc = w.locate(p);
    final lo = _width / 2, hi = w.length - _width / 2;
    if (hi < lo) return null; // the wall is shorter than the opening
    var offset = loc.along.clamp(lo, hi).toDouble();
    for (final s in openingSnaps(wallsOf(doc, host.session.floor), w, _width)) {
      if ((s - offset).abs() <= tol && s >= lo && s <= hi) {
        offset = s;
        break;
      }
    }
    final left = loc.off >= 0;
    return (wall: w, offset: offset, side: (left != _flipSide) ? 'left' : 'right', hinge: _flipHinge ? 'end' : 'start');
  }

  @override
  void point(Point2 p) {
    final at = placement(p);
    if (at == null) throw StateError(l.openingNeedsWall);
    create('opening', (id) {
      doc.setRef(id, 'wall', EntityRef(at.wall.id));
      doc.setString(id, 'kind', _kind);
      doc.setNumber(id, 'offset', at.offset);
      doc.setNumber(id, 'width', _width);
      doc.setNumber(id, 'height', _height);
      doc.setNumber(id, 'sill', _sill);
      doc.setString(id, 'hinge', at.hinge);
      doc.setString(id, 'side', at.side);
    });
    ++_placed;
  }

  /// A typed number is the width.
  @override
  void value(double v, Point2 cursor) {
    if (!(v > 0)) throw StateError(l.openingWidthPositive);
    _width = v;
  }

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      switch (o.keyword) {
        case 'Type':
          final kinds = openingKinds[kind]!;
          _kind = kinds[(kinds.indexOf(_kind) + 1) % kinds.length];
          _resetSizes();
        case 'Flip':
          _flipHinge = !_flipHinge;
        case 'Swing':
          _flipSide = !_flipSide;
      }
      return true;
    }
    return false;
  }

  /// How many this tool has placed (tests).
  int get placed => _placed;

  @override
  List<Preview> preview(Point2 cursor) {
    final at = placement(cursor);
    if (at == null) return const [];
    final w = at.wall;
    final (left, right) = w.faces;
    final a = at.offset - _width / 2, b = at.offset + _width / 2;
    final out = <Preview>[
      PreviewPolyline([w.at(a, left), w.at(b, left), w.at(b, right), w.at(a, right)], closed: true),
      PreviewLabel(
        w.at(at.offset, at.side == 'left' ? left : right),
        '${formatLength(a, _units)} | ${formatLength(w.length - b, _units)}',
      ),
    ];
    if (_kind == 'door') {
      // The leaf, open at 90°, and its swing.
      final face = at.side == 'left' ? left : right;
      final sign = at.side == 'left' ? 1.0 : -1.0;
      final hingeAlong = at.hinge == 'start' ? a : b;
      final hinge = w.at(hingeAlong, face);
      final open = hinge + w.n * (sign * _width);
      out.add(PreviewLine(hinge, open));
      final closedDir = at.hinge == 'start' ? w.u : w.u * -1;
      final start = math.atan2(closedDir.y, closedDir.x);
      final towards = math.atan2(open.y - hinge.y, open.x - hinge.x);
      var sweep = towards - start;
      while (sweep > math.pi) {
        sweep -= 2 * math.pi;
      }
      while (sweep < -math.pi) {
        sweep += 2 * math.pi;
      }
      out.add(PreviewArc(hinge, _width, start, sweep));
    }
    return out;
  }
}

String openingKindLabel(AppLocalizations l, String kind) => switch (kind) {
  'door' => l.kindDoor,
  'double_door' => l.kindDoubleDoor,
  'sliding_door' => l.kindSlidingDoor,
  'window' => l.kindWindow,
  'sliding_window' => l.kindSlidingWindow,
  'fixed_window' => l.kindFixedWindow,
  'ventilator' => l.kindVentilator,
  _ => l.kindOpening,
};

/// Columns, one per click; option Shape toggles rectangle and round, a typed number is the size.
class ColumnTool extends DraftTool {
  ColumnTool(super.host);

  String _shape = 'rectangle';
  double _size = 300;

  String get _units => host.session.units;

  @override
  DraftToolKind get kind => DraftToolKind.column;
  @override
  String get name => l.toolColumn;
  @override
  String get prompt => l.promptColumn;
  @override
  String? get info => l.columnInfo(
    _shape == 'round' ? l.shapeRound : l.shapeRectangle,
    '${formatLength(_size, _units)} ${unitSuffix(_units)}',
  );
  @override
  List<ToolOption> get options => [ToolOption('Shape', l.optionShape), ToolOption('Size', l.optionSize, short: 'z')];
  @override
  Point2? get lastPoint => null;

  @override
  void point(Point2 p) {
    create('column', (id) {
      doc.setPoint(id, 'centre', p);
      doc.setString(id, 'shape', _shape);
      doc.setNumber(id, 'width', _size);
      doc.setNumber(id, 'depth', _size);
      doc.setNumber(id, 'height', 0); // up to the slab above
    });
  }

  @override
  void value(double v, Point2 cursor) {
    if (!(v > 0)) throw StateError(l.columnSizePositive);
    _size = v;
  }

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      if (o.keyword == 'Shape') _shape = _shape == 'round' ? 'rectangle' : 'round';
      return true;
    }
    return false;
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final h = _size / 2;
    return [
      if (_shape == 'round')
        PreviewCircle(cursor, h)
      else
        PreviewPolyline([
          cursor + Point2(-h, -h),
          cursor + Point2(h, -h),
          cursor + Point2(h, h),
          cursor + Point2(-h, h),
        ], closed: true),
    ];
  }
}

/// The name the next new room is offered: "Room 3", the first number not taken.
String nextRoomName(AiocadDocument doc, AppLocalizations l) {
  final used = {for (final id in doc.list('room')) doc.entityName(id)};
  for (var n = 1; ; n++) {
    final name = l.roomDefaultName(n);
    if (!used.contains(name)) return name;
  }
}

/// Click inside a space closed by walls to name it: a new room labelled where you click, or
/// the room already labelling it, renamed.
class RoomTool extends DraftTool {
  RoomTool(super.host);

  bool _asking = false;
  PlanInfo? _info;
  int _infoRevision = -1, _infoFloor = 0;

  /// Completes when the room has been named or the dialog cancelled (tests await it).
  Future<void>? pending;

  @override
  DraftToolKind get kind => DraftToolKind.room;
  @override
  String get name => l.toolRoom;
  @override
  String get prompt => l.promptRoom;
  @override
  Point2? get lastPoint => null;
  @override
  bool get snaps => false;

  PlanInfo get _plan {
    final floor = host.session.floor;
    if (_info == null || _infoRevision != doc.revision || _infoFloor != floor) {
      _info = doc.planInfo(floor: floor);
      _infoFloor = floor;
      _infoRevision = doc.revision;
    }
    return _info!;
  }

  @override
  void point(Point2 p) {
    if (_asking) return;
    final space = _plan.spaceAt(p);
    if (space == null) throw StateError(l.roomNeedsSpace);
    _asking = true;
    final existing = space.room;
    final initial = existing != 0 ? doc.entityName(existing) : nextRoomName(doc, l);
    pending = runAsync(() async {
      final name = await host.askName(l.roomNameTitle, initial);
      _asking = false;
      if (name == null) return;
      if (existing != 0) {
        if (name != doc.entityName(existing)) host.session.rename(l.opRenameRoom, existing, name);
      } else {
        create('room', (id) {
          doc.renameEntity(id, name);
          doc.setPoint(id, 'label', p);
        });
      }
    });
  }

  @override
  void value(double v, Point2 cursor) => throw StateError(l.promptRoom);

  @override
  List<Preview> preview(Point2 cursor) {
    final space = _plan.spaceAt(cursor);
    return [if (space != null) PreviewPolyline(space.ring, closed: true)];
  }
}
