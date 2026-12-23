// SPDX-License-Identifier: GPL-3.0-or-later
// Draft tools: state machines that turn points, typed values and options into document edits,
// one transaction each (M2 plan, "Tools").
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../plan/furnish_tools.dart';
import '../plan/plan_tools.dart';
import '../plan/site.dart';
import 'annotate_tools.dart';
import 'hatch_tool.dart';
import 'modify_tools.dart';
import 'rule_tools.dart';

export 'annotate_tools.dart';
export 'dim_tools.dart';
export 'hatch_tool.dart';
export 'modify_tools.dart';
export 'rule_tools.dart';
export '../plan/furnish_tools.dart';
export '../plan/library.dart';
export '../plan/plan_tools.dart';
export '../plan/site.dart';

/// Rubber-band shapes the overlay draws while a tool runs (world mm).
sealed class Preview {
  const Preview();
}

final class PreviewLine extends Preview {
  const PreviewLine(this.a, this.b, {this.strong = false});
  final Point2 a, b;

  /// Drawn over a part of an object, to show it is picked.
  final bool strong;
}

/// A point that is picked, or would be: a mark of constant size.
final class PreviewMark extends Preview {
  const PreviewMark(this.at);
  final Point2 at;
}

final class PreviewCircle extends Preview {
  const PreviewCircle(this.centre, this.radius);
  final Point2 centre;
  final double radius;
}

/// An arc from `start` sweeping `sweep` radians (positive: counter-clockwise).
final class PreviewArc extends Preview {
  const PreviewArc(this.centre, this.radius, this.start, this.sweep);
  final Point2 centre;
  final double radius, start, sweep;
}

/// A measured value shown next to the rubber band.
final class PreviewLabel extends Preview {
  const PreviewLabel(this.at, this.text);
  final Point2 at;
  final String text;
}

final class PreviewPolyline extends Preview {
  const PreviewPolyline(this.points, {this.closed = false});
  final List<Point2> points;
  final bool closed;
}

/// A tool option shown as a chip and typed by its keyword (case-insensitive), its label, or its
/// abbreviation: the first letter unless given ("ar" for ARea, beside Angle).
final class ToolOption {
  const ToolOption(this.keyword, this.label, {this.short});
  final String keyword;
  final String label;
  final String? short;
  bool matches(String text) {
    final t = text.trim().toLowerCase();
    return t.isNotEmpty &&
        (t == keyword.toLowerCase() || t == label.toLowerCase() || t == (short ?? keyword[0]).toLowerCase());
  }
}

/// What tools need from the app.
abstract interface class ToolHost {
  DocumentSession get session;
  AppLocalizations get strings;

  /// Asks for a text and its height (mm) for the Text tool; null if cancelled.
  Future<({String text, double height})?> askText(double defaultHeight);

  /// Asks for a hatch pattern, scale and angle; null if cancelled.
  Future<HatchFill?> askHatchFill(HatchFill current);

  /// Asks for a name (a room's), starting from [initial]; null if cancelled or empty.
  Future<String?> askName(String title, String initial);

  /// Shows the library sheet (furniture, or with [symbols] the plumbing and electrical
  /// symbols) and the document's own blocks; null if dismissed.
  Future<LibraryPick?> pickLibraryItem({required bool symbols});

  /// The size of a screen pixel in the drawing (mm): how closely curves need following.
  double get pixelSize;
}

enum DraftToolKind {
  line,
  polyline,
  circle,
  arc,
  rectangle,
  point,
  text,
  hatch,
  erase,
  move,
  copy,
  rotate,
  scale,
  mirror,
  offset,
  trim,
  extend,
  fillet,
  dimLinear,
  dimAligned,
  dimAngular,
  dimRadius,
  dimDiameter,
  measure,
  // Driving dimensions (M4)
  dimSize,
  driveLinear,
  driveAligned,
  driveAngular,
  driveRadius,
  driveDiameter,
  // Constraints (M4)
  ruleCoincident,
  rulePointOnCurve,
  ruleMidpoint,
  ruleHorizontal,
  ruleVertical,
  ruleParallel,
  rulePerpendicular,
  ruleTangent,
  ruleEqual,
  ruleConcentric,
  ruleSymmetric,
  ruleFixed,
  // Plan mode (M3)
  wall,
  door,
  window,
  opening,
  column,
  room,
  library,
  symbols,
  place,
  makeBlock,
  plot,
  setbacks,
  north,
  autoDimensions,
}

abstract class DraftTool {
  DraftTool(this.host);

  final ToolHost host;
  AppLocalizations get l => host.strings;
  AiocadDocument get doc => host.session.document;

  DraftToolKind get kind;
  String get name;
  String get prompt;
  List<ToolOption> get options => const [];

  /// A result to show above the prompt (Measure).
  String? get info => null;

  /// The previous point: relative input, tracking, perpendicular and tangent snaps start here.
  Point2? get lastPoint;

  /// Set by the controller: call after an asynchronous step (a dialog) changed the tool, with
  /// the message to show if it failed.
  void Function(String? message)? onAsync;

  /// Runs an asynchronous step, then tells the controller (errors become the prompt message).
  Future<void> runAsync(Future<void> Function() step) async {
    String? message;
    try {
      await step();
    } on StateError catch (e) {
      message = e.message;
    } on AiocadCoreException catch (e) {
      message = e.message;
    }
    onAsync?.call(message);
  }

  /// The tool has finished (the controller then drops it).
  bool get done => _done;
  bool _done = false;
  void finish() => _done = true;

  /// The step that follows once this tool has finished (a dimension's size).
  DraftTool? next;

  /// The object snap behind the point given to [point]; null for a typed or tracked one.
  Snap? snap;

  void point(Point2 p);

  /// False: a click ends the tool and does what it would without one.
  bool get takesPoints => true;

  /// A tool whose input is a text ([text]), not points, starts with this in the command line,
  /// selected; null for the others.
  String? get initialText => null;

  /// Whether a phone opens its keyboard for [initialText].
  bool get focus => false;

  void text(String text) {}

  /// A bare number. By default a distance along the cursor's direction from the last point.
  void value(double v, Point2 cursor) {
    final from = lastPoint;
    if (from == null) throw StateError(l.draftNeedPoint);
    final d = cursor - from;
    final len = math.sqrt(d.x * d.x + d.y * d.y);
    if (len == 0) throw StateError(l.draftNeedDirection);
    point(from + d * (v / len));
  }

  /// A typed option; false if the tool has none like it.
  bool option(String text) => false;

  /// "Select objects": clicks and boxes add to the session's selection until Enter, which
  /// calls [enter].
  bool get selecting => false;

  /// How a typed single number is read: a length by default (a distance from the last point,
  /// a radius); Rotate reads an angle and Scale a factor.
  ExprExpect get valueExpect => ExprExpect.length;

  /// Points snap (object snaps, grid, tracking). A tool that picks inside areas turns it off.
  bool get snaps => true;

  /// The next click picks one entity ([pickEntity]) rather than a point.
  bool get picksEntity => false;

  /// The entity under the cursor (0: none), while the tool picks.
  int hovered = 0;

  /// The entity under a click, and where it was picked.
  void pickEntity(int id, Point2 at) {}

  /// Enter or right-click: finish what's there.
  void enter() => finish();

  /// Esc: drop what isn't committed.
  void cancel() => finish();

  List<Preview> preview(Point2 cursor);

  /// Creates a drawing entity in one transaction (on the current layer).
  int create(String type, void Function(int id) set) => host.session.edit(name, () {
    final id = doc.createEntity(type);
    set(id);
    return id;
  });
}

DraftTool makeTool(DraftToolKind kind, ToolHost host) => switch (kind) {
  DraftToolKind.line => LineTool(host),
  DraftToolKind.polyline => PolylineTool(host),
  DraftToolKind.circle => CircleTool(host),
  DraftToolKind.arc => ArcTool(host),
  DraftToolKind.rectangle => RectangleTool(host),
  DraftToolKind.point => PointTool(host),
  DraftToolKind.text => TextTool(host),
  DraftToolKind.hatch => HatchTool(host),
  DraftToolKind.erase => EraseTool(host),
  DraftToolKind.move => TransformTool(host, TransformKind.move),
  DraftToolKind.copy => TransformTool(host, TransformKind.copy),
  DraftToolKind.rotate => TransformTool(host, TransformKind.rotate),
  DraftToolKind.scale => TransformTool(host, TransformKind.scale),
  DraftToolKind.mirror => MirrorTool(host),
  DraftToolKind.offset => OffsetTool(host),
  DraftToolKind.trim => TrimExtendTool(host, extend: false),
  DraftToolKind.extend => TrimExtendTool(host, extend: true),
  DraftToolKind.fillet => FilletTool(host),
  DraftToolKind.dimLinear => LinearDimTool(host, aligned: false),
  DraftToolKind.dimAligned => LinearDimTool(host, aligned: true),
  DraftToolKind.dimAngular => AngularDimTool(host),
  DraftToolKind.dimRadius => RadialDimTool(host, diameter: false),
  DraftToolKind.dimDiameter => RadialDimTool(host, diameter: true),
  DraftToolKind.driveLinear => LinearDimTool(host, aligned: false, driving: true),
  DraftToolKind.driveAligned => LinearDimTool(host, aligned: true, driving: true),
  DraftToolKind.driveAngular => AngularDimTool(host, driving: true),
  DraftToolKind.driveRadius => RadialDimTool(host, diameter: false, driving: true),
  DraftToolKind.driveDiameter => RadialDimTool(host, diameter: true, driving: true),
  DraftToolKind.ruleCoincident ||
  DraftToolKind.rulePointOnCurve ||
  DraftToolKind.ruleMidpoint ||
  DraftToolKind.ruleHorizontal ||
  DraftToolKind.ruleVertical ||
  DraftToolKind.ruleParallel ||
  DraftToolKind.rulePerpendicular ||
  DraftToolKind.ruleTangent ||
  DraftToolKind.ruleEqual ||
  DraftToolKind.ruleConcentric ||
  DraftToolKind.ruleSymmetric ||
  DraftToolKind.ruleFixed => RuleTool(host, kind),
  DraftToolKind.dimSize => throw StateError('a dimension asks for its size'),
  DraftToolKind.measure => MeasureTool(host),
  DraftToolKind.wall => WallTool(host),
  DraftToolKind.door || DraftToolKind.window || DraftToolKind.opening => OpeningTool(host, kind),
  DraftToolKind.column => ColumnTool(host),
  DraftToolKind.room => RoomTool(host),
  DraftToolKind.library => PickItemTool(host, symbols: false),
  DraftToolKind.symbols => PickItemTool(host, symbols: true),
  DraftToolKind.place => throw StateError('the Place tool starts from the library'),
  DraftToolKind.makeBlock => MakeBlockTool(host),
  DraftToolKind.plot => PlotTool(host),
  DraftToolKind.setbacks => SetbacksTool(host),
  DraftToolKind.north => NorthTool(host),
  DraftToolKind.autoDimensions => AutoDimensionsTool(host),
};

/// Consecutive lines, each its own entity and transaction (as AutoCAD's LINE).
class LineTool extends DraftTool {
  LineTool(super.host);

  final _points = <Point2>[];
  final _created = <int>[];

  @override
  DraftToolKind get kind => DraftToolKind.line;
  @override
  String get name => l.toolLine;
  @override
  String get prompt => _points.isEmpty ? l.promptFirstPoint : l.promptNextPoint;
  @override
  List<ToolOption> get options => [
    if (_created.length >= 2) ToolOption('Close', l.optionClose),
    if (_points.isNotEmpty) ToolOption('Undo', l.optionUndo),
  ];
  @override
  Point2? get lastPoint => _points.isEmpty ? null : _points.last;

  @override
  void point(Point2 p) {
    if (_points.isNotEmpty) {
      if (p == _points.last) return; // a zero-length line isn't valid
      final a = _points.last;
      _created.add(
        create('line', (id) {
          doc.setPoint(id, 'start', a);
          doc.setPoint(id, 'end', p);
        }),
      );
    }
    _points.add(p);
  }

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      if (o.keyword == 'Close') {
        point(_points.first);
        finish();
      } else {
        // Undo the last segment (its own transaction), or forget the first point.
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
  List<Preview> preview(Point2 cursor) => _points.isEmpty ? const [] : [PreviewLine(_points.last, cursor)];
}

/// One polyline of straight segments, created when finished.
class PolylineTool extends DraftTool {
  PolylineTool(super.host);

  final _points = <Point2>[];

  @override
  DraftToolKind get kind => DraftToolKind.polyline;
  @override
  String get name => l.toolPolyline;
  @override
  String get prompt => _points.isEmpty ? l.promptFirstPoint : l.promptNextPointOrEnter;
  @override
  List<ToolOption> get options => [
    if (_points.length >= 3) ToolOption('Close', l.optionClose),
    if (_points.isNotEmpty) ToolOption('Undo', l.optionUndo),
  ];
  @override
  Point2? get lastPoint => _points.isEmpty ? null : _points.last;

  @override
  void point(Point2 p) {
    if (_points.isNotEmpty && p == _points.last) return;
    _points.add(p);
  }

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      if (o.keyword == 'Close') {
        _commit(closed: true);
      } else {
        _points.removeLast();
      }
      return true;
    }
    return false;
  }

  void _commit({required bool closed}) {
    if (_points.length >= 2) {
      final pts = [for (final p in _points) PointW(p.x, p.y)];
      create('polyline', (id) {
        doc.setPoints(id, 'vertices', pts);
        if (closed) doc.setBool(id, 'closed', true);
      });
    }
    finish();
  }

  @override
  void enter() => _commit(closed: false);

  @override
  List<Preview> preview(Point2 cursor) => _points.isEmpty
      ? const []
      : [
          PreviewPolyline([..._points, cursor]),
        ];
}

/// Centre, then a point on the circle or a typed radius (option Diameter: a typed diameter).
class CircleTool extends DraftTool {
  CircleTool(super.host);

  Point2? _centre;
  bool _diameter = false;

  @override
  DraftToolKind get kind => DraftToolKind.circle;
  @override
  String get name => l.toolCircle;
  @override
  String get prompt => _centre == null ? l.promptCentre : (_diameter ? l.promptDiameter : l.promptRadius);
  @override
  List<ToolOption> get options => [if (_centre != null && !_diameter) ToolOption('Diameter', l.optionDiameter)];
  @override
  Point2? get lastPoint => _centre;

  @override
  void point(Point2 p) {
    final c = _centre;
    if (c == null) {
      _centre = p;
      return;
    }
    final d = p - c;
    _radius(math.sqrt(d.x * d.x + d.y * d.y) * (_diameter ? 0.5 : 1));
  }

  @override
  void value(double v, Point2 cursor) {
    if (_centre == null) return super.value(v, cursor);
    _radius(_diameter ? v / 2 : v);
  }

  void _radius(double r) {
    if (!(r > 0)) throw StateError(l.draftRadiusPositive);
    final c = _centre!;
    create('circle', (id) {
      doc.setPoint(id, 'centre', c);
      doc.setNumber(id, 'radius', r);
    });
    finish();
  }

  @override
  bool option(String text) {
    if (_centre != null && !_diameter && ToolOption('Diameter', l.optionDiameter).matches(text)) {
      _diameter = true;
      return true;
    }
    return false;
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final c = _centre;
    if (c == null) return const [];
    final d = cursor - c;
    final r = math.sqrt(d.x * d.x + d.y * d.y);
    return [PreviewCircle(c, _diameter ? r / 2 : r), PreviewLine(c, cursor)];
  }
}

/// The circle through three points, or null if they are in a line.
({Point2 centre, double radius})? circleThrough(Point2 a, Point2 b, Point2 c) {
  final d = 2 * (a.x * (b.y - c.y) + b.x * (c.y - a.y) + c.x * (a.y - b.y));
  final scale = math.max(1.0, [a, b, c].map((p) => p.x.abs() + p.y.abs()).reduce(math.max));
  if (d.abs() < 1e-12 * scale * scale) return null;
  final a2 = a.x * a.x + a.y * a.y, b2 = b.x * b.x + b.y * b.y, c2 = c.x * c.x + c.y * c.y;
  final ux = (a2 * (b.y - c.y) + b2 * (c.y - a.y) + c2 * (a.y - b.y)) / d;
  final uy = (a2 * (c.x - b.x) + b2 * (a.x - c.x) + c2 * (b.x - a.x)) / d;
  final centre = Point2(ux, uy);
  final r = math.sqrt((a.x - ux) * (a.x - ux) + (a.y - uy) * (a.y - uy));
  return (centre: centre, radius: r);
}

/// The arc from `a` through `b` to `c`: centre, radius, start angle and signed sweep (radians).
({Point2 centre, double radius, double start, double sweep})? arcThrough(Point2 a, Point2 b, Point2 c) {
  final circle = circleThrough(a, b, c);
  if (circle == null) return null;
  final o = circle.centre;
  double ang(Point2 p) => math.atan2(p.y - o.y, p.x - o.x);
  double ccw(double from, double to) {
    var s = to - from;
    while (s < 0) {
      s += 2 * math.pi;
    }
    while (s >= 2 * math.pi) {
      s -= 2 * math.pi;
    }
    return s;
  }

  final a0 = ang(a), a1 = ang(b), a2 = ang(c);
  final sweepCcw = ccw(a0, a2);
  // Through b counter-clockwise from a to c, or the other way round.
  final viaB = ccw(a0, a1) <= sweepCcw;
  return (centre: o, radius: circle.radius, start: a0, sweep: viaB ? sweepCcw : sweepCcw - 2 * math.pi);
}

/// Start point, a point on the arc, end point.
class ArcTool extends DraftTool {
  ArcTool(super.host);

  final _points = <Point2>[];

  @override
  DraftToolKind get kind => DraftToolKind.arc;
  @override
  String get name => l.toolArc;
  @override
  String get prompt => switch (_points.length) {
    0 => l.promptArcStart,
    1 => l.promptArcSecond,
    _ => l.promptArcEnd,
  };
  @override
  Point2? get lastPoint => _points.isEmpty ? null : _points.last;

  @override
  void point(Point2 p) {
    if (_points.isNotEmpty && p == _points.last) return;
    if (_points.length < 2) {
      _points.add(p);
      return;
    }
    final arc = arcThrough(_points[0], _points[1], p);
    if (arc == null) throw StateError(l.draftPointsInLine);
    // The entity's arc runs counter-clockwise from start_angle to end_angle (degrees).
    final s = arc.sweep >= 0 ? arc.start : arc.start + arc.sweep;
    final e = s + arc.sweep.abs();
    create('arc', (id) {
      doc.setPoint(id, 'centre', arc.centre);
      doc.setNumber(id, 'radius', arc.radius);
      doc.setNumber(id, 'start_angle', s * 180 / math.pi);
      doc.setNumber(id, 'end_angle', e * 180 / math.pi);
    });
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) {
    if (_points.isEmpty) return const [];
    if (_points.length == 1) return [PreviewLine(_points[0], cursor)];
    final arc = arcThrough(_points[0], _points[1], cursor);
    if (arc == null) {
      return [
        PreviewPolyline([_points[0], _points[1], cursor]),
      ];
    }
    return [PreviewArc(arc.centre, arc.radius, arc.start, arc.sweep)];
  }
}

/// Two opposite corners: a closed four-vertex polyline.
class RectangleTool extends DraftTool {
  RectangleTool(super.host);

  Point2? _first;

  @override
  DraftToolKind get kind => DraftToolKind.rectangle;
  @override
  String get name => l.toolRectangle;
  @override
  String get prompt => _first == null ? l.promptCorner : l.promptOtherCorner;
  @override
  Point2? get lastPoint => _first;

  static List<Point2> corners(Point2 a, Point2 b) => [a, Point2(b.x, a.y), b, Point2(a.x, b.y)];

  @override
  void point(Point2 p) {
    final a = _first;
    if (a == null) {
      _first = p;
      return;
    }
    if (a.x == p.x || a.y == p.y) throw StateError(l.draftRectangleFlat);
    create('polyline', (id) {
      doc.setPoints(id, 'vertices', [for (final c in corners(a, p)) PointW(c.x, c.y)]);
      doc.setBool(id, 'closed', true);
    });
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final a = _first;
    return a == null ? const [] : [PreviewPolyline(corners(a, cursor), closed: true)];
  }
}

/// Point entities, one per point, until Enter or Esc.
class PointTool extends DraftTool {
  PointTool(super.host);

  Point2? _last;

  @override
  DraftToolKind get kind => DraftToolKind.point;
  @override
  String get name => l.toolPoint;
  @override
  String get prompt => l.promptPoint;
  @override
  Point2? get lastPoint => _last;

  @override
  void point(Point2 p) {
    create('point', (id) => doc.setPoint(id, 'position', p));
    _last = p;
  }

  @override
  List<Preview> preview(Point2 cursor) => const [];
}

/// A position, then the text and its height.
class TextTool extends DraftTool {
  TextTool(super.host);

  bool _asking = false;
  Point2? _at;

  @override
  DraftToolKind get kind => DraftToolKind.text;
  @override
  String get name => l.toolText;
  @override
  String get prompt => l.promptTextPosition;
  @override
  Point2? get lastPoint => _at;

  /// Completes when the text has been created or the dialog cancelled (tests await it).
  Future<void>? pending;

  @override
  void point(Point2 p) {
    if (_asking) return;
    _asking = true;
    _at = p;
    final height = doc.getNumber(AC_ENTITY_DOCUMENT, 'dim_text_height');
    pending = host.askText(height).then((r) {
      _asking = false;
      if (r != null && r.text.trim().isNotEmpty) {
        create('text', (id) {
          doc.setPoint(id, 'position', p);
          doc.setString(id, 'text', r.text);
          doc.setNumber(id, 'height', r.height);
          if (r.text.contains('\n')) doc.setBool(id, 'multiline', true);
        });
      }
      finish();
    });
  }

  @override
  List<Preview> preview(Point2 cursor) => const [];
}
