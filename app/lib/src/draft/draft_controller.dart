// SPDX-License-Identifier: GPL-3.0-or-later
// Draft-mode input: cursor, snaps, tracking, typed commands and coordinates, and the active
// tool. Widgets feed it pointer positions and text; it drives the tools.
import 'dart:async' show unawaited;
import 'dart:ui' show Offset;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';

import '../model/session.dart' show DrawnOn;
import 'constraint_ui.dart' show isRule;
import 'coords.dart';
import 'grips.dart';
import 'tools.dart';

/// Command-line aliases (as AutoCAD's defaults).
const toolAliases = {
  'l': DraftToolKind.line,
  'line': DraftToolKind.line,
  'pl': DraftToolKind.polyline,
  'pline': DraftToolKind.polyline,
  'polyline': DraftToolKind.polyline,
  'c': DraftToolKind.circle,
  'circle': DraftToolKind.circle,
  'a': DraftToolKind.arc,
  'arc': DraftToolKind.arc,
  'rec': DraftToolKind.rectangle,
  'rectang': DraftToolKind.rectangle,
  'rectangle': DraftToolKind.rectangle,
  'el': DraftToolKind.ellipse,
  'ellipse': DraftToolKind.ellipse,
  'spl': DraftToolKind.spline,
  'spline': DraftToolKind.spline,
  'pol': DraftToolKind.polygon,
  'polygon': DraftToolKind.polygon,
  'slot': DraftToolKind.slot,
  'po': DraftToolKind.point,
  'point': DraftToolKind.point,
  't': DraftToolKind.text,
  'dt': DraftToolKind.text,
  'text': DraftToolKind.text,
  'e': DraftToolKind.erase,
  'erase': DraftToolKind.erase,
  'm': DraftToolKind.move,
  'move': DraftToolKind.move,
  'co': DraftToolKind.copy,
  'cp': DraftToolKind.copy,
  'copy': DraftToolKind.copy,
  'ro': DraftToolKind.rotate,
  'rotate': DraftToolKind.rotate,
  'sc': DraftToolKind.scale,
  'scale': DraftToolKind.scale,
  'mi': DraftToolKind.mirror,
  'mirror': DraftToolKind.mirror,
  'o': DraftToolKind.offset,
  'offset': DraftToolKind.offset,
  'tr': DraftToolKind.trim,
  'trim': DraftToolKind.trim,
  'ex': DraftToolKind.extend,
  'extend': DraftToolKind.extend,
  'h': DraftToolKind.hatch,
  'bh': DraftToolKind.hatch,
  'hatch': DraftToolKind.hatch,
  'f': DraftToolKind.fillet,
  'fillet': DraftToolKind.fillet,
  'cha': DraftToolKind.chamfer,
  'chamfer': DraftToolKind.chamfer,
  'ar': DraftToolKind.array,
  'array': DraftToolKind.array,
  'br': DraftToolKind.breakAt,
  'break': DraftToolKind.breakAt,
  'j': DraftToolKind.join,
  'join': DraftToolKind.join,
  'ma': DraftToolKind.matchProperties,
  'matchprop': DraftToolKind.matchProperties,
  'dli': DraftToolKind.dimLinear,
  'dimlinear': DraftToolKind.dimLinear,
  'dal': DraftToolKind.dimAligned,
  'dimaligned': DraftToolKind.dimAligned,
  'dan': DraftToolKind.dimAngular,
  'dimangular': DraftToolKind.dimAngular,
  'dra': DraftToolKind.dimRadius,
  'dimradius': DraftToolKind.dimRadius,
  'ddi': DraftToolKind.dimDiameter,
  'dimdiameter': DraftToolKind.dimDiameter,
  'dcl': DraftToolKind.driveLinear,
  'dclinear': DraftToolKind.driveLinear,
  'dca': DraftToolKind.driveAligned,
  'dcaligned': DraftToolKind.driveAligned,
  'dcan': DraftToolKind.driveAngular,
  'dcangular': DraftToolKind.driveAngular,
  'dcr': DraftToolKind.driveRadius,
  'dcradius': DraftToolKind.driveRadius,
  'dcd': DraftToolKind.driveDiameter,
  'dcdiameter': DraftToolKind.driveDiameter,
  'gcc': DraftToolKind.ruleCoincident,
  'gccoincident': DraftToolKind.ruleCoincident,
  'gcon': DraftToolKind.rulePointOnCurve,
  'gconcurve': DraftToolKind.rulePointOnCurve,
  'gcmid': DraftToolKind.ruleMidpoint,
  'gcmidpoint': DraftToolKind.ruleMidpoint,
  'gch': DraftToolKind.ruleHorizontal,
  'gchorizontal': DraftToolKind.ruleHorizontal,
  'gcv': DraftToolKind.ruleVertical,
  'gcvertical': DraftToolKind.ruleVertical,
  'gcpar': DraftToolKind.ruleParallel,
  'gcparallel': DraftToolKind.ruleParallel,
  'gcperp': DraftToolKind.rulePerpendicular,
  'gcperpendicular': DraftToolKind.rulePerpendicular,
  'gctan': DraftToolKind.ruleTangent,
  'gctangent': DraftToolKind.ruleTangent,
  'gceq': DraftToolKind.ruleEqual,
  'gcequal': DraftToolKind.ruleEqual,
  'gccon': DraftToolKind.ruleConcentric,
  'gcconcentric': DraftToolKind.ruleConcentric,
  'gcsym': DraftToolKind.ruleSymmetric,
  'gcsymmetric': DraftToolKind.ruleSymmetric,
  'gcf': DraftToolKind.ruleFixed,
  'gcfix': DraftToolKind.ruleFixed,
  'autoconstrain': DraftToolKind.autoConstrain,
  'gcauto': DraftToolKind.autoConstrain,
  'x': DraftToolKind.explode,
  'explode': DraftToolKind.explode,
  'av': DraftToolKind.addVertex,
  'addvertex': DraftToolKind.addVertex,
  'rv': DraftToolKind.removeVertex,
  'removevertex': DraftToolKind.removeVertex,
  'mea': DraftToolKind.measure,
  'measuregeom': DraftToolKind.measure,
  'di': DraftToolKind.measure,
  'dist': DraftToolKind.measure,
  'wa': DraftToolKind.wall,
  'wall': DraftToolKind.wall,
  'do': DraftToolKind.door,
  'door': DraftToolKind.door,
  'wi': DraftToolKind.window,
  'window': DraftToolKind.window,
  'op': DraftToolKind.opening,
  'opening': DraftToolKind.opening,
  'col': DraftToolKind.column,
  'column': DraftToolKind.column,
  'st': DraftToolKind.stair,
  'stair': DraftToolKind.stair,
  'beam': DraftToolKind.beam,
  'slab': DraftToolKind.slab,
  'roof': DraftToolKind.roof,
  'gable': DraftToolKind.gable,
  'im': DraftToolKind.picture,
  'xr': DraftToolKind.link,
  'xref': DraftToolKind.link,
  'link': DraftToolKind.link,
  'image': DraftToolKind.picture,
  'picture': DraftToolKind.picture,
  'rm': DraftToolKind.room,
  'room': DraftToolKind.room,
  'lib': DraftToolKind.library,
  'library': DraftToolKind.library,
  'sym': DraftToolKind.symbols,
  'symbols': DraftToolKind.symbols,
  'b': DraftToolKind.makeBlock,
  'block': DraftToolKind.makeBlock,
  'plot': DraftToolKind.plot,
  'sb': DraftToolKind.setbacks,
  'setbacks': DraftToolKind.setbacks,
  'north': DraftToolKind.north,
  'ad': DraftToolKind.autoDimensions,
  'project': DraftToolKind.project,
  'prj': DraftToolKind.project,
  'viewbase': DraftToolKind.partView,
  'vb': DraftToolKind.partView,
  'viewproj': DraftToolKind.projectView,
  'vp': DraftToolKind.projectView,
  'viewsection': DraftToolKind.sectionView,
  'vs': DraftToolKind.sectionView,
  'mview': DraftToolKind.drawingView,
  'mv': DraftToolKind.drawingView,
  'dor': DraftToolKind.dimOrdinate,
  'dimordinate': DraftToolKind.dimOrdinate,
  'dre': DraftToolKind.dimAgain,
  'vd': DraftToolKind.viewDimensions,
  'viewdim': DraftToolKind.viewDimensions,
  'dimreassociate': DraftToolKind.dimAgain,
  'le': DraftToolKind.leader,
  'holenote': DraftToolKind.holeNote,
  'hn': DraftToolKind.holeNote,
  'mld': DraftToolKind.leader,
  'mleader': DraftToolKind.leader,
  'leader': DraftToolKind.leader,
  'cm': DraftToolKind.centreMark,
  'centermark': DraftToolKind.centreMark,
  'centremark': DraftToolKind.centreMark,
  'cl': DraftToolKind.centreLine,
  'centerline': DraftToolKind.centreLine,
  'centreline': DraftToolKind.centreLine,
  'tb': DraftToolKind.table,
  'table': DraftToolKind.table,
  'att': DraftToolKind.field,
  'attdef': DraftToolKind.field,
  'field': DraftToolKind.field,
};

/// A selection box being dragged (world mm). Left to right selects what is inside (window);
/// right to left also what it crosses (crossing).
final class SelectionBox {
  const SelectionBox(this.from, this.to);
  final Point2 from, to;
  bool get crossing => to.x < from.x;
}

/// Grips show on at most this many selected entities (they would hide the drawing).
const maxGripEntities = 50;

class DraftController extends ChangeNotifier {
  DraftController({required this.host, required this.viewport, required this.evaluate});

  final ToolHost host;
  final AiocadViewportController viewport;
  final Evaluate evaluate;

  DraftTool? _tool;
  DraftTool? get tool => _tool;

  /// The tool started last, to start it again.
  DraftToolKind? last;

  /// The raw cursor (world mm) and the point a click would place there.
  Point2 cursor = const Point2(0, 0);
  Snap? snap;
  Point2 get effective => snap?.kind != null ? snap!.point : _tracked ?? cursor;
  Point2? _tracked;

  bool osnap = true;
  bool ortho = false;

  /// Keep what drawing implies as constraints. In a drawing off unless asked for: most shouldn't
  /// resist being edited. On in sketches, whose sizes are meant to be changed. Sheets have none.
  bool get auto => switch (host.session.drawnOn) {
    DrawnOn.sketch => _autoSketch,
    DrawnOn.sheet => false,
    DrawnOn.drawing => _autoDrawing,
  };
  set auto(bool on) => host.session.sketch != 0 ? _autoSketch = on : _autoDrawing = on;
  bool _autoDrawing = false, _autoSketch = true;
  bool polar = false;
  bool gridSnap = false;
  Set<SnapKind> snapKinds = SnapKind.defaults;
  double polarStepDeg = 15;

  /// Snap aperture (logical pixels): larger for touch.
  double aperture = 12;

  /// The last error or hint, for the prompt line; cleared by the next input.
  String? get message => _message;
  String? _message;
  set message(String? m) {
    _message = m;
    _notice = null;
    refusedBy = const {};
  }

  /// Something the last edit did that its author may not expect (constraints it removed).
  String? get notice => _notice;
  String? _notice;

  /// The constraints that made the engine refuse the last edit; their glyphs turn red.
  Set<int> refusedBy = const {};

  /// Bumped when a typed point lands, so the overlay can flash it (tests read it too).
  int placed = 0;

  /// The entity under the mouse (highlighted) when the next click would pick or select.
  int hovered = 0;

  SelectionBox? box;
  Grip? hotGrip;

  /// The drag of [hotGrip] when constraints hold its entity: the engine solves where it can go.
  RuleDrag? get ruleDrag => _ruleDrag;
  RuleDrag? _ruleDrag;
  Point2? _draggedTo;

  /// The grips of the selected entities, when no tool runs.
  List<Grip> get grips {
    if (_tool != null) return const [];
    final sel = host.session.selection;
    if (sel.isEmpty || sel.length > maxGripEntities) return const [];
    final doc = host.session.document;
    return [for (final id in sel) ...gripsOf(doc, id, drawn: viewport.drawnPoints)];
  }

  /// Whether a click places a point (a drawing tool, or a modify tool's point step).
  bool get placesPoints {
    final t = _tool;
    return t != null && !t.selecting && !t.picksEntity && !t.picksShape && t.takesPoints;
  }

  /// Picking and selecting take the entity under the cursor; [hover] keeps it highlighted.
  bool get _picking => _tool == null || (!placesPoints && !_tool!.picksShape);

  /// The entity at a point of the screen where [cursor] is, or the sketch for one of its axes.
  int _entityAt(Offset screen) {
    final id = viewport.pickAt(screen, radius: aperture / 2);
    final sketch = host.session.sketch;
    if (id != 0 || sketch == 0 || !(_tool?.picksAxes ?? false)) return id;
    return cursor.x.abs() <= _reach || cursor.y.abs() <= _reach ? sketch : 0;
  }

  double get _reach => aperture / 2 * viewport.view2d.value.mmPerLogicalPixel;

  /// The face or edge of the part at a point of the screen.
  ShapeRef? _shapeAt(Offset screen) {
    for (final h in viewport.pick3d(screen, radius: aperture / 2)) {
      if (h.ref.kind == 'edge' || h.ref.kind == 'face') return h.ref;
    }
    return null;
  }

  ShapeRef? _hoveredShape;
  void _hoverShape(ShapeRef? ref) {
    if (ref == _hoveredShape) return;
    _hoveredShape = ref;
    viewport.setShapes(hovered: [?ref]);
  }

  // ------------------------------------------------------------------ tools

  void start(DraftToolKind kind) {
    last = kind;
    _tool?.cancel();
    message = null;
    box = null;
    _dropDrag();
    if (!worksOn(kind, host.session.drawnOn)) {
      _tool = null;
      message = worksElsewhere(host.strings, kind, host.session.drawnOn);
      _hoverShape(null);
      notifyListeners();
      return;
    }
    // A constraint that fits the selection is added to it at once, as the Constrain bar does.
    if (ruleOfTool[kind] case final rule?) {
      _tool = null;
      for (final s in suggestions) {
        if (s.kind != rule) continue;
        constrain(s);
        return;
      }
    }
    // Erase with a selection finishes at once.
    _guard(() => _tool = makeTool(kind, host));
    _attach(_tool);
    _settle();
    _update();
  }

  /// Runs a tool that was made for the selection.
  void run(DraftTool t) {
    _tool?.cancel();
    message = null;
    box = null;
    _dropDrag();
    _tool = t;
    _attach(t);
    _update();
  }

  /// Lets a tool report the end of an asynchronous step (a dialog, the library sheet).
  void _attach(DraftTool? t) {
    if (t == null) return;
    t.onAsync = (m) {
      if (_tool != t) return;
      if (m != null) message = m;
      _settle();
      if (_tool != null) _update();
    };
    if (t is PickItemTool) {
      t.picked.then((pick) {
        if (_tool != t) return;
        _tool = pick == null ? null : PlaceItemTool(host, pick);
        _attach(_tool);
        _settle();
        if (_tool != null) _update();
      });
    }
  }

  /// Ends the tool after Enter, Esc or completion.
  void _settle() {
    if (_tool case final t? when t.done) {
      _tool = t.next;
      _attach(_tool);
    }
    if (!(_tool?.picksShape ?? false)) _hoverShape(null);
    notifyListeners();
  }

  void enter() {
    final t = _tool;
    if (t == null) return;
    _guard(t.enter);
    _settle();
  }

  /// Esc: ends the tool; without one, nothing is selected any more.
  void escape() {
    if (_tool == null) host.session.selection = const [];
    drop();
  }

  /// Ends the tool and whatever is being dragged, because something else shows now. What is selected stays.
  void drop() {
    box = null;
    _dropDrag();
    if (_tool case final t?) {
      t.cancel();
      _tool = null;
      message = null;
      _hoverShape(null);
    }
    notifyListeners();
  }

  // ------------------------------------------------------------------ constraints

  /// The one selected constraint, if nothing else is selected.
  int? get selectedRule {
    final id = _tool == null ? host.session.selected : null;
    return id != null && isRule(host.session.document.entityType(id)) ? id : null;
  }

  /// The one selected dimension, if it is on objects and can drive them.
  int? get selectedDimension {
    final id = _tool == null ? host.session.selected : null;
    final doc = host.session.document;
    return id != null && doc.entityType(id) == 'dimension' && canDrive(doc, id) ? id : null;
  }

  List<RuleSuggestion> _suggestions = const [];
  List<DimensionOffer> _dimensions = const [];
  (int, List<int>)? _suggestedFor;

  /// The constraints that fit the selection, while no tool runs.
  List<RuleSuggestion> get suggestions => _suggest() ? _suggestions : const [];

  /// The driving dimensions that fit it.
  List<DimensionOffer> get dimensions => _suggest() ? _dimensions : const [];

  bool _suggest() {
    final sel = host.session.selection;
    if (_tool != null || sel.isEmpty || sel.length > maxGripEntities || host.session.sheet != 0) return false;
    final doc = host.session.document;
    final key = (doc.revision, sel);
    final last = _suggestedFor;
    if (last == null || last.$1 != key.$1 || !listEquals(last.$2, sel)) {
      _suggestions = doc.suggestRules(sel);
      _dimensions = dimensionOffers(doc, sel);
      _suggestedFor = key;
    }
    return true;
  }

  /// Adds the suggested constraints, in one transaction. Ones the drawing already keeps, or
  /// can't, are refused with the constraints they clash with.
  bool constrain(RuleSuggestion s) {
    message = null;
    final session = host.session;
    final ok = _guard(
      () => session.edit(host.strings.opConstrain, strict: true, () {
        for (final anchors in s.each) {
          final id = session.document.createEntity('constraint');
          session.document.setString(id, 'kind', s.kind);
          session.document.setAnchors(id, 'anchors', anchors);
        }
      }),
    );
    notifyListeners();
    return ok;
  }

  /// Replaces the selection (from a glyph or the state chip), as a click in the drawing would.
  void select(List<int> ids) {
    message = null;
    host.session.selection = ids;
    notifyListeners();
  }

  /// Shows [text] by the command line, until the next step.
  void say(String text) {
    message = text;
    notifyListeners();
  }

  /// Selects what the selected constraint is on.
  void selectRuleObjects() {
    final rule = selectedRule;
    if (rule == null) return;
    final doc = host.session.document;
    select([
      for (final a in doc.getAnchors(rule, 'anchors'))
        if (doc.entityType(a.id) != 'sketch') a.id, // its origin or an axis
    ]);
  }

  void deleteRule() {
    final rule = selectedRule;
    if (rule == null) return;
    message = null;
    _guard(() => host.session.erase(host.strings.toolErase, [rule]));
    notifyListeners();
  }

  // ------------------------------------------------------------------ cursor

  /// The pointer moved to `screen` (logical pixels in the viewport).
  void hover(Offset screen) {
    cursor = viewport.view2d.value.screenToWorld(screen);
    final b = box;
    if (b != null) box = SelectionBox(b.from, cursor);
    if (_tool?.picksShape ?? false) _hoverShape(_shapeAt(screen));
    final pick = _picking && box == null && hotGrip == null ? _entityAt(screen) : 0;
    if (pick != hovered) {
      hovered = pick;
      _tool?.hovered = pick;
      viewport.setHover(pick);
    }
    _update();
  }

  /// The cursor moved to `world` (mm): typed input and tests.
  void aim(Point2 world) {
    cursor = world;
    _update();
  }

  void _update() {
    _tool?.reach = _reach;
    if ((!placesPoints || !_tool!.snaps) && hotGrip == null) {
      // Selecting and picking work on the raw cursor.
      snap = null;
      _tracked = null;
      notifyListeners();
      return;
    }
    final from = hotGrip?.at ?? _tool?.lastPoint;
    final kinds = {if (osnap) ...snapKinds, if (gridSnap) SnapKind.grid};
    snap = kinds.isEmpty
        ? null
        : viewport.snap(cursor, aperture: aperture, kinds: kinds, from: from, gridMm: viewport.view2d.value.gridMinor);
    if (snap?.kind == null) snap = null;
    _tracked = null;
    if (from != null && snap == null && (hotGrip != null || (_tool?.tracks ?? true))) {
      if (ortho) {
        _tracked = trackPolar(from, cursor, 90);
      } else if (polar) {
        // Within 3 logical pixels' worth of angle of a step, at the cursor's distance.
        _tracked = trackPolar(from, cursor, polarStepDeg, withinDeg: 2);
        if (_tracked == cursor) _tracked = null;
      }
    }
    if (_ruleDrag case final drag? when hotGrip != null && effective != _draggedTo) {
      _draggedTo = effective;
      drag.move(effective);
    }
    notifyListeners();
  }

  /// A click or a tap at `screen`. A tool placing points takes the effective point; otherwise
  /// the entity there is picked for the tool, or added to the selection (with `shift`, taken
  /// out). A tap on nothing clears the selection when no tool runs.
  void click(Offset screen, {bool shift = false}) {
    _leaveText();
    hover(screen);
    final t = _tool;
    message = null;
    if (t != null && placesPoints) {
      final p = effective;
      t
        ..snap = snap
        ..tracked = _tracked != null
        ..auto = auto;
      _guard(() => t.point(p));
    } else if (t != null && t.picksShape) {
      if (_shapeAt(screen) case final shape?) {
        _guard(() => t.pickShape(shape));
      } else {
        message = host.strings.projectNothingThere;
      }
    } else {
      final id = _entityAt(screen);
      if (t != null && t.picksEntity) {
        if (id == 0) {
          message = host.strings.draftNoObject;
        } else {
          final at = cursor;
          _guard(() => t.pickEntity(id, at));
        }
      } else if (id != 0) {
        _select([id], remove: shift);
      } else if (t == null && !shift) {
        host.session.selection = const [];
        if (host.session.plans) _tapDimension();
      }
    }
    _settle();
    _update();
  }

  /// The plan's automatic dimensions aren't objects: tapping one asks for its length.
  void _tapDimension() {
    final d = host.session.document.planDimensionAt(cursor, aperture / 2 * host.pixelSize, floor: host.session.floor);
    if (d == null) return;
    if (d.from == PlanDimensionEdit.none && d.to == PlanDimensionEdit.none) {
      message = host.strings.planDimensionFixed;
    } else {
      unawaited(host.editPlanDimension(d));
    }
  }

  /// A press in the drawing ends a tool that only takes text.
  void _leaveText() {
    if (_tool?.takesPoints ?? true) return;
    _tool = null;
    message = null;
    notifyListeners();
  }

  void _select(List<int> picked, {bool remove = false}) {
    final ids = host.session.withGroups(picked);
    final sel = host.session.selection;
    host.session.selection = remove
        ? [
            for (final s in sel)
              if (!ids.contains(s)) s,
          ]
        : [...sel, ...ids];
  }

  /// Before a menu at `screen`: what is there becomes the selection, unless it is part of it already.
  /// Where nothing is, the selection stays.
  void selectForMenu(Offset screen) {
    final id = _entityAt(screen);
    if (id != 0 && !host.session.selection.contains(id)) select(host.session.withGroups([id]));
  }

  /// All that is drawn and can be selected here.
  void selectAll() {
    if (_tool?.picksEntity ?? false) return;
    const most = 1e9; // mm
    select(viewport.pickBox(const Point2(-most, -most), const Point2(most, most), crossing: false));
  }

  /// The grip within reach of `screen`, if grips show.
  Grip? gripAt(Offset screen) {
    final v = viewport.view2d.value;
    Grip? best;
    var bestD = aperture * aperture;
    for (final g in grips) {
      final d = (v.worldToScreen(g.at) - screen).distanceSquared;
      if (d <= bestD) {
        bestD = d;
        best = g;
      }
    }
    return best;
  }

  /// A press that may become a drag: a grip (no tool), or a selection box when it starts on
  /// nothing (`box`: also on an entity, as a touch long-press does). True if a drag began.
  bool beginDrag(Offset screen, {bool forceBox = false}) {
    if (placesPoints) return false;
    _leaveText();
    cursor = viewport.view2d.value.screenToWorld(screen);
    final g = _tool == null ? gripAt(screen) : null;
    if (g != null) {
      _dropDrag();
      hotGrip = g;
      final doc = host.session.document;
      if (g.part case final part? when doc.isConstrained(g.id)) {
        _guard(() {
          _ruleDrag = RuleDrag(
            doc,
            g.id,
            part,
            tolerance: 0.25 * viewport.view2d.value.mmPerPixel,
            onSolved: notifyListeners,
          );
        });
      }
      _update();
      return true;
    }
    if (_tool != null && (_tool!.picksEntity || _tool!.picksShape)) return false;
    if (forceBox || viewport.pickAt(screen, radius: aperture / 2) == 0) {
      box = SelectionBox(cursor, cursor);
      notifyListeners();
      return true;
    }
    return false;
  }

  void dragTo(Offset screen) => hover(screen);

  void _dropDrag() {
    hotGrip = null;
    _draggedTo = null;
    _ruleDrag?.dispose();
    _ruleDrag = null;
  }

  /// Drops a grip drag or box without applying it.
  void escapeDrag() {
    _dropDrag();
    box = null;
    _update();
  }

  /// Ends a drag at `screen`. Returns false if it barely moved (the caller treats it as a
  /// click).
  bool endDrag(Offset screen, {bool shift = false}) {
    hover(screen);
    final g = hotGrip;
    final b = box;
    hotGrip = null;
    box = null;
    final v = viewport.view2d.value;
    if (g != null) {
      final to = effective;
      if ((v.worldToScreen(to) - v.worldToScreen(g.at)).distance < 2) {
        _dropDrag();
        _update();
        return false;
      }
      if (_ruleDrag case final drag?) {
        unawaited(_finishDrag(drag, to));
        return true;
      }
      _guard(() => host.session.edit(host.strings.opStretch, () => g.apply(host.session.document, to)));
      _update();
      return true;
    }
    if (b != null) {
      if ((v.worldToScreen(b.to) - v.worldToScreen(b.from)).distance < 4) {
        notifyListeners();
        return false;
      }
      _select(viewport.pickBox(b.from, b.to, crossing: b.crossing), remove: shift);
      notifyListeners();
      return true;
    }
    return false;
  }

  /// Writes the last place of a constrained drag, once it is solved.
  Future<void> _finishDrag(RuleDrag drag, Point2 to) async {
    if (to != _draggedTo) drag.move(to);
    await drag.settled;
    if (_ruleDrag != drag) return; // dropped meanwhile
    _guard(() {
      if (drag.error case final e?) throw e;
      if (drag.outline.isEmpty) {
        message = host.strings.dragHeld;
      } else {
        host.session.edit(host.strings.opStretch, drag.apply);
      }
    });
    _dropDrag();
    _update();
  }

  // ------------------------------------------------------------------ typing

  /// A line typed into the command bar. Returns false if it wasn't understood (the bar keeps
  /// the text so it can be corrected).
  bool submit(String text) {
    final t = text.trim();
    message = null;
    if (t.isEmpty) {
      // Enter on an empty bar ends the tool; with none, it would repeat the last command.
      enter();
      return true;
    }
    final lower = t.toLowerCase();
    final tool = _tool;
    if (tool?.initialText != null) {
      // A word may be a variable; if it isn't one, it may start another command.
      final alias = _isVariable(t) ? null : toolAliases[lower];
      if (alias != null) {
        start(alias);
        return true;
      }
      final ok = _guard(() {
        if (!tool!.option(t)) tool.text(t);
      });
      _settle();
      _update();
      return ok;
    }
    tool
      ?..snap = null
      ..tracked = false
      ..auto = auto;
    PointInput? input;
    if (tool != null && !_guard(() => input = parsePointInput(t, evaluate, single: tool.valueExpect))) {
      notifyListeners();
      return false;
    }
    // Tool options first ("C" closes a line rather than starting a circle).
    if (tool != null && RegExp(r'^[A-Za-z]+$').hasMatch(t)) {
      var handled = false;
      if (_guard(() => handled = tool.option(t)) && handled) {
        _settle();
        _update();
        return true;
      }
    }
    final alias = toolAliases[lower];
    if (alias != null) {
      start(alias);
      return true;
    }
    if ((lower == 'u' || lower == 'undo') && tool == null) {
      host.session.undo();
      notifyListeners();
      return true;
    }
    if (tool == null || (input == null && RegExp(r'^[A-Za-z]+$').hasMatch(t) && !_isVariable(t))) {
      message = host.strings.draftUnknownCommand(t);
      notifyListeners();
      return false;
    }
    final last = tool.lastPoint;
    final ok = _guard(() {
      switch (input) {
        case AbsolutePoint(:final point):
          tool.typedPoint(point);
        case RelativePoint(:final delta):
          tool.point((last ?? const Point2(0, 0)) + delta);
        case DistanceInput(:final distance):
          // Direct distance along the tracked direction when tracking holds it.
          tool.tracked = _tracked != null;
          tool.value(distance, effective);
        case null:
          // A word: neither option nor alias; maybe a variable, as a distance.
          tool.tracked = _tracked != null;
          tool.value(evaluate(t, tool.valueExpect), effective);
      }
    });
    if (ok) ++placed;
    _settle();
    _update();
    return ok;
  }

  bool _isVariable(String name) {
    try {
      evaluate(name, ExprExpect.length);
      return true;
    } on Object {
      return false;
    }
  }

  /// Runs `f`, turning tool and expression errors into the prompt-line message.
  bool _guard(void Function() f) {
    final doc = host.session.document;
    final revision = doc.revision;
    try {
      f();
      if (doc.revision != revision) {
        final lost = doc.lostRules;
        if (lost > 0) _notice = host.strings.rulesRemoved(lost);
      }
      return true;
    } on ExpressionError catch (e) {
      message = e.message;
    } on StateError catch (e) {
      message = e.message;
    } on AiocadCoreException catch (e) {
      message = e.message;
      if (e.refusedByRules) refusedBy = doc.conflicts.toSet();
    }
    return false;
  }

  void toggle({bool? osnap, bool? ortho, bool? polar, bool? gridSnap, bool? auto}) {
    if (auto != null) this.auto = auto;
    if (osnap != null) this.osnap = osnap;
    if (ortho != null) {
      this.ortho = ortho;
      if (ortho) this.polar = false;
    }
    if (polar != null) {
      this.polar = polar;
      if (polar) this.ortho = false;
    }
    if (gridSnap != null) this.gridSnap = gridSnap;
    _update();
  }

  @override
  void dispose() {
    _dropDrag();
    _tool?.cancel();
    super.dispose();
  }
}
