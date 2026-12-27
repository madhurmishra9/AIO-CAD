// SPDX-License-Identifier: GPL-3.0-or-later
// Draft tools: state machines that turn points, typed values and options into document edits,
// one transaction each (M2 plan, "Tools").
import 'dart:async';
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../part/project_tool.dart';
import '../plan/building_tools.dart';
import '../plan/furnish_tools.dart';
import '../plan/plan_tools.dart';
import '../plan/site.dart';
import '../sheet/note_tools.dart';
import '../sheet/sheet_dims.dart';
import '../sheet/sheet_tools.dart';
import 'annotate_tools.dart';
import 'array_tool.dart';
import 'auto_rules.dart';
import 'hatch_tool.dart';
import 'modify_tools.dart';
import 'link_tool.dart';
import 'picture_tools.dart';
import 'rule_tools.dart';
import 'shape_tools.dart';

export 'annotate_tools.dart';
export 'array_tool.dart';
export 'dim_tools.dart';
export 'hatch_tool.dart';
export 'link_tool.dart';
export 'modify_tools.dart';
export 'picture_tools.dart';
export 'rule_tools.dart';
export 'shape_tools.dart';
export '../part/project_tool.dart';
export '../plan/building_tools.dart';
export '../plan/furnish_tools.dart';
export '../plan/library.dart';
export '../plan/outline_tool.dart';
export '../plan/plan_tools.dart';
export '../plan/site.dart';
export '../sheet/sheet_tools.dart';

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

  /// Reads another drawing to link to, from [path] or a file the user picks (null: cancelled).
  /// Throws [StateError] with the reason if it can't be read.
  Future<LinkedFile?> readLink(String? path);

  /// Asks for a PNG or JPEG file; null if cancelled.
  Future<PickedPicture?> pickPicture();

  /// Finds the constraints that [ids] nearly keep and lists them; the ones to add, or null if
  /// cancelled.
  Future<List<RuleSuggestion>?> reviewRules(List<int> ids);

  /// Asks whether to go on although [n] constraints will be removed.
  Future<bool> confirmLostRules(int n);

  /// Lets the user type a length into an automatic dimension of the plan.
  Future<void> editPlanDimension(PlanDimension dimension);

  /// The size of a screen pixel in the drawing (mm): how closely curves need following.
  double get pixelSize;

  /// The view it draws in.
  AiocadViewportController get viewport;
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
  picture,
  pictureScale,
  pictureReplace,
  link,
  linkUpdate,
  linkReplace,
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
  chamfer,
  array,
  breakAt,
  join,
  matchProperties,
  paste,
  dimLinear,
  dimAligned,
  dimAngular,
  dimRadius,
  dimDiameter,
  dimOrdinate,
  measure,
  // Driving dimensions (M4)
  dimSize,
  driveLinear,
  driveAligned,
  driveAngular,
  driveRadius,
  driveDiameter,
  printWindow,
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
  autoConstrain,
  explode,
  addVertex,
  removeVertex,
  // Plan mode (M3)
  wall,
  door,
  window,
  opening,
  column,
  room,
  stair,
  beam,
  slab,
  roof,
  gable,
  library,
  symbols,
  place,
  makeBlock,
  plot,
  setbacks,
  north,
  autoDimensions,
  // Sketches (M5)
  project,
  // Sheets (M6)
  partView,
  projectView,
  sectionView,
  drawingView,
  leader,
  centreMark,
  centreLine,
  table,
  field,
  dimAgain,
  viewDimensions,
  // More shapes (M7)
  ellipse,
  spline,
  polygon,
  slot,
  holeNote,
}

/// Tools for what a sketch can't hold: it has curves, points, dimensions and constraints.
const _notInSketches = {
  DraftToolKind.link,
  DraftToolKind.linkUpdate,
  DraftToolKind.linkReplace,
  DraftToolKind.picture,
  DraftToolKind.pictureScale,
  DraftToolKind.pictureReplace,
  DraftToolKind.text,
  DraftToolKind.hatch,
  DraftToolKind.printWindow,
  DraftToolKind.wall,
  DraftToolKind.door,
  DraftToolKind.window,
  DraftToolKind.opening,
  DraftToolKind.column,
  DraftToolKind.stair,
  DraftToolKind.beam,
  DraftToolKind.slab,
  DraftToolKind.roof,
  DraftToolKind.gable,
  DraftToolKind.room,
  DraftToolKind.library,
  DraftToolKind.symbols,
  DraftToolKind.place,
  DraftToolKind.makeBlock,
  DraftToolKind.plot,
  DraftToolKind.setbacks,
  DraftToolKind.north,
  DraftToolKind.autoDimensions,
  DraftToolKind.dimOrdinate,
  DraftToolKind.field,
};

const _onlyOnSheets = {
  DraftToolKind.partView,
  DraftToolKind.projectView,
  DraftToolKind.sectionView,
  DraftToolKind.drawingView,
  DraftToolKind.leader,
  DraftToolKind.holeNote,
  DraftToolKind.centreMark,
  DraftToolKind.centreLine,
  DraftToolKind.table,
  DraftToolKind.dimAgain,
  DraftToolKind.viewDimensions,
};

/// Tools for what a sheet can't hold: it has views, and what is drawn over them. Nothing on it is
/// held by constraints, and the building is in the plan.
bool _notOnSheets(DraftToolKind kind) =>
    ruleOfTool.containsKey(kind) ||
    const {
      DraftToolKind.autoConstrain,
      DraftToolKind.driveLinear,
      DraftToolKind.driveAligned,
      DraftToolKind.driveAngular,
      DraftToolKind.driveRadius,
      DraftToolKind.driveDiameter,
      DraftToolKind.printWindow,
      DraftToolKind.link,
      DraftToolKind.linkUpdate,
      DraftToolKind.linkReplace,
      DraftToolKind.wall,
      DraftToolKind.door,
      DraftToolKind.window,
      DraftToolKind.opening,
      DraftToolKind.column,
      DraftToolKind.stair,
      DraftToolKind.beam,
      DraftToolKind.slab,
      DraftToolKind.roof,
      DraftToolKind.gable,
      DraftToolKind.room,
      DraftToolKind.library,
      DraftToolKind.symbols,
      DraftToolKind.place,
      DraftToolKind.makeBlock,
      DraftToolKind.plot,
      DraftToolKind.setbacks,
      DraftToolKind.north,
      DraftToolKind.autoDimensions,
      DraftToolKind.project,
    }.contains(kind);

/// Whether a tool works where the user is drawing.
bool worksOn(DraftToolKind kind, DrawnOn on) => switch (on) {
  DrawnOn.sketch => !_notInSketches.contains(kind) && !_onlyOnSheets.contains(kind),
  DrawnOn.sheet => !_notOnSheets(kind),
  DrawnOn.drawing => kind != DraftToolKind.project && !_onlyOnSheets.contains(kind),
};

/// Why it doesn't.
String worksElsewhere(AppLocalizations l, DraftToolKind kind, DrawnOn on) => switch (on) {
  _ when _onlyOnSheets.contains(kind) => l.onlyOnSheet,
  DrawnOn.sketch => l.notInSketch,
  DrawnOn.sheet => l.notOnSheet,
  DrawnOn.drawing => l.onlyInSketch,
};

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

  /// Whether ortho and polar tracking place its points; false where it picks what is there.
  bool get tracks => true;

  /// How far around the pointer it finds things, mm: set by the controller.
  double reach = 1;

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

  /// Whether ortho or polar tracking placed that point.
  bool tracked = false;

  /// Keep what drawing implies as constraints (the Auto toggle).
  bool auto = false;

  void point(Point2 p);

  /// A point typed as x,y. A tool that asks for a size here takes the numbers themselves.
  void typedPoint(Point2 p) => point(p);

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

  /// With a mouse, the second point can be where a drag from the first one ends.
  bool get drags => false;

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

  /// A sketch's axes and origin can be picked too, where nothing is drawn: [pickEntity] then gets
  /// the sketch.
  bool get picksAxes => false;

  /// The next click picks a face or an edge of the part behind the sketch ([pickShape]).
  bool get picksShape => false;
  void pickShape(ShapeRef shape) {}

  /// Enter or right-click: finish what's there.
  void enter() => finish();

  /// Esc: drop what isn't committed.
  void cancel() => finish();

  List<Preview> preview(Point2 cursor);

  /// In a transaction: a new entity where the user is drawing, on the sketch or sheet if there is one.
  int newEntity(String type) {
    final id = doc.createEntity(type);
    if (host.session.space case final space when space != 0) doc.setRef(id, 'owner', EntityRef(space));
    if (type == 'dimension' && host.session.dimStyle != 0) doc.setRef(id, 'style', EntityRef(host.session.dimStyle));
    if (const ['text', 'field', 'leader', 'table'].contains(type)) doc.setString(id, 'font', host.session.textFont);
    return id;
  }

  /// Creates a drawing entity in one transaction (on the current layer).
  int create(String type, void Function(int id) set) => host.session.edit(name, () {
    final id = newEntity(type);
    set(id);
    return id;
  });
}

/// How tall a new text is, mm: as the dimensions here.
double newTextHeight(DocumentSession s) => s.sheet == 0
    ? s.document.getNumber(AC_ENTITY_DOCUMENT, 'dim_text_height')
    : s.document.getNumber(s.sheet, 'text_height');

DraftTool makeTool(DraftToolKind kind, ToolHost host) => switch (kind) {
  // On a sheet, one tool for them all: it measures parts, drawings and what is on the paper.
  DraftToolKind.dimLinear ||
  DraftToolKind.dimAligned ||
  DraftToolKind.dimAngular ||
  DraftToolKind.dimRadius ||
  DraftToolKind.dimDiameter when host.session.sheet != 0 => SheetDimTool(host, kind),
  DraftToolKind.dimOrdinate => SheetDimTool(host, kind),
  DraftToolKind.dimAgain => SheetDimTool.again(host, _selectedDimension(host)),
  DraftToolKind.leader => LeaderTool(host),
  DraftToolKind.holeNote => HoleNoteTool(host),
  DraftToolKind.centreMark => CentreMarkTool(host),
  DraftToolKind.centreLine => CentreLineTool(host),
  DraftToolKind.table => TableTool(host),
  DraftToolKind.field => FieldTool(host),
  DraftToolKind.viewDimensions => ViewDimensionsTool(host),
  DraftToolKind.line => LineTool(host),
  DraftToolKind.polyline => PolylineTool(host),
  DraftToolKind.circle => CircleTool(host),
  DraftToolKind.arc => ArcTool(host),
  DraftToolKind.rectangle => RectangleTool(host),
  DraftToolKind.ellipse => EllipseTool(host),
  DraftToolKind.spline => SplineTool(host),
  DraftToolKind.polygon => PolygonTool(host),
  DraftToolKind.slot => SlotTool(host),
  DraftToolKind.point => PointTool(host),
  DraftToolKind.text => TextTool(host),
  DraftToolKind.hatch => HatchTool(host),
  DraftToolKind.picture => PictureTool(host),
  DraftToolKind.pictureScale => PictureScaleTool(host),
  DraftToolKind.pictureReplace => PictureTool(host, replace: true),
  DraftToolKind.link => LinkTool(host, LinkMode.place),
  DraftToolKind.linkUpdate => LinkTool(host, LinkMode.update),
  DraftToolKind.linkReplace => LinkTool(host, LinkMode.replace),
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
  DraftToolKind.chamfer => ChamferTool(host),
  DraftToolKind.array => ArrayTool(host),
  DraftToolKind.breakAt => BreakTool(host),
  DraftToolKind.join => JoinTool(host),
  DraftToolKind.matchProperties => MatchTool(host),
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
  DraftToolKind.autoConstrain => AutoConstrainTool(host),
  DraftToolKind.explode => ExplodeTool(host),
  DraftToolKind.addVertex => VertexTool(host, add: true),
  DraftToolKind.removeVertex => VertexTool(host, add: false),
  DraftToolKind.dimSize => throw StateError('a dimension asks for its size'),
  DraftToolKind.paste => throw StateError('it needs what to paste'),
  DraftToolKind.printWindow => throw StateError('the PDF dialog asks for a window'),
  DraftToolKind.measure => MeasureTool(host),
  DraftToolKind.wall => WallTool(host),
  DraftToolKind.door || DraftToolKind.window || DraftToolKind.opening => OpeningTool(host, kind),
  DraftToolKind.column => ColumnTool(host),
  DraftToolKind.stair => StairTool(host),
  DraftToolKind.beam => BeamTool(host),
  DraftToolKind.slab => SlabTool(host),
  DraftToolKind.roof => RoofTool(host),
  DraftToolKind.gable => GableTool(host),
  DraftToolKind.room => RoomTool(host),
  DraftToolKind.library => PickItemTool(host, symbols: false),
  DraftToolKind.symbols => PickItemTool(host, symbols: true),
  DraftToolKind.place => throw StateError('the Place tool starts from the library'),
  DraftToolKind.makeBlock => MakeBlockTool(host),
  DraftToolKind.plot => PlotTool(host),
  DraftToolKind.setbacks => SetbacksTool(host),
  DraftToolKind.north => NorthTool(host),
  DraftToolKind.autoDimensions => AutoDimensionsTool(host),
  DraftToolKind.project => ProjectTool(host),
  DraftToolKind.partView => PartViewTool(host),
  DraftToolKind.projectView => ProjectViewTool(host),
  DraftToolKind.sectionView => SectionViewTool(host),
  DraftToolKind.drawingView => DrawingViewTool(host),
};

int _selectedDimension(ToolHost host) {
  final sel = host.session.selection;
  if (sel.length == 1 && host.session.document.entityType(sel.single) == 'dimension') return sel.single;
  throw StateError(host.strings.dimAgainSelect);
}

/// Consecutive lines, each its own entity and transaction (as AutoCAD's LINE).
class LineTool extends DraftTool {
  LineTool(super.host);

  final _points = <PlacedPoint>[];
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
  Point2? get lastPoint => _points.isEmpty ? null : _points.last.at;

  @override
  void point(Point2 p) => _add(placed(p));

  void _add(PlacedPoint p) {
    if (_points.isNotEmpty) {
      if (p.at == _points.last.at) return; // a zero-length line isn't valid
      final a = _points.last;
      // A line starts where the one before ended.
      final from = _created.isEmpty ? a : PlacedPoint(a.at, on: Anchor(_created.last, 'end'));
      _created.add(
        create('line', (id) {
          doc.setPoint(id, 'start', a.at);
          doc.setPoint(id, 'end', p.at);
          keep([from.join(Anchor(id, 'start')), p.join(Anchor(id, 'end')), p.along(a, Anchor(id))]);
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
        _add(PlacedPoint(_points.first.at, on: Anchor(_created.first, 'start')));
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
  List<Preview> preview(Point2 cursor) => _points.isEmpty ? const [] : [PreviewLine(_points.last.at, cursor)];
}

/// One polyline of straight segments, created when finished.
class PolylineTool extends DraftTool {
  PolylineTool(super.host);

  final _points = <PlacedPoint>[];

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
  Point2? get lastPoint => _points.isEmpty ? null : _points.last.at;

  @override
  void point(Point2 p) {
    if (_points.isNotEmpty && p == _points.last.at) return;
    _points.add(placed(p));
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
      final pts = [for (final p in _points) PointW(p.at.x, p.at.y)];
      create('polyline', (id) {
        doc.setPoints(id, 'vertices', pts);
        if (closed) doc.setBool(id, 'closed', true);
        keep([
          for (final (i, p) in _points.indexed) p.join(Anchor(id, 'v$i')),
          for (var i = 1; i < _points.length; ++i) _points[i].along(_points[i - 1], Anchor(id, 's${i - 1}')),
        ]);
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
          PreviewPolyline([for (final p in _points) p.at, cursor]),
        ];
}

/// Centre, then a point on the circle or a typed radius (option Diameter: a typed diameter).
class CircleTool extends DraftTool {
  CircleTool(super.host);

  PlacedPoint? _centre;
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
  Point2? get lastPoint => _centre?.at;

  @override
  void point(Point2 p) {
    final c = _centre;
    if (c == null) {
      _centre = placed(p);
      return;
    }
    final d = p - c.at;
    _radius(math.sqrt(d.x * d.x + d.y * d.y) * (_diameter ? 0.5 : 1), _diameter ? null : placed(p));
  }

  @override
  void value(double v, Point2 cursor) {
    if (_centre == null) return super.value(v, cursor);
    _radius(_diameter ? v / 2 : v);
  }

  /// [through]: the point on the circle that gave the radius.
  void _radius(double r, [PlacedPoint? through]) {
    if (!(r > 0)) throw StateError(l.draftRadiusPositive);
    final c = _centre!;
    create('circle', (id) {
      doc.setPoint(id, 'centre', c.at);
      doc.setNumber(id, 'radius', r);
      keep([c.join(Anchor(id, 'centre')), _through(through, id)]);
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
    final d = cursor - c.at;
    final r = math.sqrt(d.x * d.x + d.y * d.y);
    return [PreviewCircle(c.at, _diameter ? r / 2 : r), PreviewLine(c.at, cursor)];
  }
}

/// Keeps the point that [p] was snapped to on the new round object [id].
RuleSuggestion? _through(PlacedPoint? p, int id) => switch (p) {
  PlacedPoint(:final on?, onCurve: false) => RuleSuggestion('point_on_curve', [
    [on, Anchor(id)],
  ]),
  _ => null,
};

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

/// The arc of radius [r] from [a] to [b], counter-clockwise: the shorter one, or, for a radius below
/// zero, the longer one. Null if they are too far apart.
({Point2 centre, double radius, double start, double sweep})? arcOfRadius(Point2 a, Point2 b, double r) {
  final d = b - a, half = math.sqrt(d.x * d.x + d.y * d.y) / 2, r2 = r * r;
  if (half == 0 || r.abs() < half * (1 - 1e-12)) return null;
  final h = math.sqrt(math.max(0, r2 - half * half)) * (r < 0 ? -1 : 1);
  final centre = (a + b) * 0.5 + Point2(-d.y, d.x) * (h / (2 * half));
  final start = math.atan2(a.y - centre.y, a.x - centre.x);
  var sweep = math.atan2(b.y - centre.y, b.x - centre.x) - start;
  while (sweep <= 0) {
    sweep += 2 * math.pi;
  }
  return (centre: centre, radius: r.abs(), start: start, sweep: sweep);
}

/// Start point, a point on the arc, end point; or, by its options, centre, start and end, or start,
/// end and radius.
class ArcTool extends DraftTool {
  ArcTool(super.host);

  final _points = <PlacedPoint>[];
  _ArcBy _by = _ArcBy.points;

  @override
  DraftToolKind get kind => DraftToolKind.arc;
  @override
  String get name => l.toolArc;
  @override
  String get prompt => switch ((_by, _points.length)) {
    (_ArcBy.centre, 0) => l.promptCentre,
    (_ArcBy.centre, 1) || (_, 0) => l.promptArcStart,
    (_ArcBy.points, 1) => l.promptArcSecond,
    (_ArcBy.radius, 2) => l.promptArcRadius,
    _ => l.promptArcEnd,
  };
  @override
  List<ToolOption> get options => [
    if (_by == _ArcBy.points && _points.isEmpty) ToolOption('Centre', l.optionCentre),
    if (_by == _ArcBy.points && _points.length == 1) ToolOption('Radius', l.optionRadius),
  ];
  @override
  Point2? get lastPoint => _points.isEmpty ? null : (_by == _ArcBy.centre ? _points.first : _points.last).at;

  @override
  bool option(String text) {
    final o = options.where((o) => o.matches(text)).firstOrNull;
    if (o == null) return false;
    _by = o.keyword == 'Centre' ? _ArcBy.centre : _ArcBy.radius;
    return true;
  }

  /// The arc if [p] is its third point.
  ({Point2 centre, double radius, double start, double sweep})? _arc(Point2 p) {
    final a = _points[0].at, b = _points[1].at;
    switch (_by) {
      case _ArcBy.points:
        return arcThrough(a, b, p);
      case _ArcBy.radius:
        return arcThrough(a, p, b);
      case _ArcBy.centre:
        final from = b - a, to = p - a;
        if (p == a) return null;
        final start = math.atan2(from.y, from.x);
        var sweep = math.atan2(to.y, to.x) - start;
        while (sweep <= 1e-12) {
          sweep += 2 * math.pi;
        }
        return sweep > 2 * math.pi - 1e-9
            ? null
            : (centre: a, radius: math.sqrt(from.x * from.x + from.y * from.y), start: start, sweep: sweep);
    }
  }

  @override
  void point(Point2 p) {
    if (_points.isNotEmpty && p == _points.last.at) return;
    if (_points.length < 2) {
      _points.add(placed(p));
      return;
    }
    final arc = _arc(p);
    if (arc == null) throw StateError(l.draftPointsInLine);
    final here = placed(p);
    switch (_by) {
      case _ArcBy.points:
        _create(arc, first: _points[0], last: here, through: _points[1]);
      case _ArcBy.radius:
        _create(arc, first: _points[0], last: _points[1], through: here);
      case _ArcBy.centre:
        _create(arc, centre: _points[0], first: _points[1]);
    }
  }

  @override
  void value(double v, Point2 cursor) {
    if (_by != _ArcBy.radius || _points.length < 2) return super.value(v, cursor);
    final arc = arcOfRadius(_points[0].at, _points[1].at, v);
    if (arc == null) throw StateError(l.draftRadiusShort);
    _create(arc, first: _points[0], last: _points[1]);
  }

  void _create(
    ({Point2 centre, double radius, double start, double sweep}) arc, {
    PlacedPoint? centre,
    PlacedPoint? first,
    PlacedPoint? last,
    PlacedPoint? through,
  }) {
    // The entity's arc runs counter-clockwise from start_angle to end_angle (degrees).
    final s = arc.sweep >= 0 ? arc.start : arc.start + arc.sweep;
    final e = s + arc.sweep.abs();
    create('arc', (id) {
      doc.setPoint(id, 'centre', arc.centre);
      doc.setNumber(id, 'radius', arc.radius);
      doc.setNumber(id, 'start_angle', s * 180 / math.pi);
      doc.setNumber(id, 'end_angle', e * 180 / math.pi);
      final (a, b) = arc.sweep >= 0 ? ('start', 'end') : ('end', 'start');
      keep([
        centre?.join(Anchor(id, 'centre')),
        first?.join(Anchor(id, a)),
        last?.join(Anchor(id, b)),
        _through(through, id),
      ]);
    });
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) {
    if (_points.isEmpty) return const [];
    if (_points.length == 1) return [PreviewLine(_points[0].at, cursor)];
    final arc = _arc(cursor);
    if (arc == null) {
      return [
        PreviewPolyline([_points[0].at, _points[1].at, cursor]),
      ];
    }
    return [
      PreviewArc(arc.centre, arc.radius, arc.start, arc.sweep),
      if (_by == _ArcBy.centre) PreviewLine(arc.centre, cursor),
    ];
  }
}

enum _ArcBy { points, centre, radius }

/// Two corners of the part of the drawing to print; nothing is drawn.
class PrintWindowTool extends DraftTool {
  PrintWindowTool(super.host);

  Point2? _first;
  final _picked = Completer<PdfBox?>();

  /// The window, or null once the tool was cancelled.
  Future<PdfBox?> get picked => _picked.future;

  @override
  DraftToolKind get kind => DraftToolKind.printWindow;
  @override
  String get name => l.toolPrintWindow;
  @override
  String get prompt => _first == null ? l.promptCorner : l.promptOtherCorner;
  @override
  Point2? get lastPoint => _first;
  @override
  bool get drags => _first != null;

  @override
  void point(Point2 p) {
    final a = _first;
    if (a == null) {
      _first = p;
      return;
    }
    if (a.x == p.x || a.y == p.y) throw StateError(l.draftRectangleFlat);
    finish();
    _picked.complete(PdfBox(math.min(a.x, p.x), math.min(a.y, p.y), math.max(a.x, p.x), math.max(a.y, p.y)));
  }

  @override
  void enter() => cancel();

  @override
  void cancel() {
    finish();
    if (!_picked.isCompleted) _picked.complete(null);
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final a = _first;
    return a == null ? const [] : [PreviewPolyline(RectangleTool.corners(a, cursor), closed: true)];
  }
}

/// Two opposite corners: a closed four-vertex polyline.
class RectangleTool extends DraftTool {
  RectangleTool(super.host);

  PlacedPoint? _first;

  @override
  DraftToolKind get kind => DraftToolKind.rectangle;
  @override
  String get name => l.toolRectangle;
  @override
  String get prompt => _first == null ? l.promptCorner : l.promptOtherCorner;
  @override
  Point2? get lastPoint => _first?.at;

  static List<Point2> corners(Point2 a, Point2 b) => [a, Point2(b.x, a.y), b, Point2(a.x, b.y)];

  @override
  void point(Point2 p) {
    final a = _first;
    if (a == null) {
      _first = placed(p);
      return;
    }
    if (a.at.x == p.x || a.at.y == p.y) throw StateError(l.draftRectangleFlat);
    create('polyline', (id) {
      doc.setPoints(id, 'vertices', [for (final c in corners(a.at, p)) PointW(c.x, c.y)]);
      doc.setBool(id, 'closed', true);
      RuleSuggestion sides(String kind, String a, String b) => RuleSuggestion(kind, [
        [Anchor(id, a)],
        [Anchor(id, b)],
      ]);
      keep([
        sides('horizontal', 's0', 's2'),
        sides('vertical', 's1', 's3'),
        a.join(Anchor(id, 'v0')),
        placed(p).join(Anchor(id, 'v2')),
      ]);
    });
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final a = _first;
    return a == null ? const [] : [PreviewPolyline(corners(a.at, cursor), closed: true)];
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
    create('point', (id) {
      doc.setPoint(id, 'position', p);
      keep([placed(p).join(Anchor(id))]);
    });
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
    pending = host.askText(newTextHeight(host.session)).then((r) {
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
